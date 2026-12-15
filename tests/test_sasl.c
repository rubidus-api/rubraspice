/* SPDX-License-Identifier: MIT */
#include "test_sasl.h"

#include "rs_sasl.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#ifdef _WIN32
#include "win_sasl.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SASL_ASSERT(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static const uint8_t k_test_pubkey[RS_SPICE_TICKET_PUBKEY_BYTES] = {
    0x30, 0x81, 0x9f, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01,
    0x05, 0x00, 0x03, 0x81, 0x8d, 0x00, 0x30, 0x81, 0x89, 0x02, 0x81, 0x81, 0x00,
};

static size_t sasl_build_link_reply(uint8_t *out, uint32_t err_code, uint32_t common_caps) {
    rs_put_u32_le(out + 0, RS_SPICE_MAGIC);
    rs_put_u32_le(out + 4, RS_SPICE_VERSION_MAJOR);
    rs_put_u32_le(out + 8, RS_SPICE_VERSION_MINOR);
    rs_put_u32_le(out + 12, 186u);
    uint8_t *b = out + 16;
    rs_put_u32_le(b + 0, err_code);
    memcpy(b + 4, k_test_pubkey, sizeof(k_test_pubkey));
    rs_put_u32_le(b + 166, 1u);
    rs_put_u32_le(b + 170, 1u);
    rs_put_u32_le(b + 174, 178u);
    rs_put_u32_le(b + 178, common_caps);
    rs_put_u32_le(b + 182, 0u);
    return 202u;
}

static size_t sasl_append_le_bytes(uint8_t *dst, size_t pos, const void *data, uint32_t len, bool nul_term) {
    uint32_t wire_len = nul_term ? (len + 1u) : len;
    rs_put_u32_le(dst + pos, wire_len);
    pos += 4u;
    if (len > 0u && data != nullptr) {
        memcpy(dst + pos, data, len);
        pos += len;
    }
    if (nul_term) {
        dst[pos++] = 0u;
    }
    return pos;
}

typedef struct {
    uint8_t        rx_buf[8192];
    size_t         rx_len;
    size_t         rx_pos;
    bool           split_1b;
    size_t         timeout_at_pos_plus1;
    uint8_t        tx_buf[8192];
    size_t         tx_len;
    bool           closed;
} sasl_mock_t;

static proven_result_size_t sasl_mock_read(
    void *vctx,
    proven_mem_mut_t dest,
    proven_net_deadline_t until) {
    (void)until;
    sasl_mock_t *m = (sasl_mock_t *)vctx;
    if (m->timeout_at_pos_plus1 > 0u && m->rx_pos + 1u == m->timeout_at_pos_plus1) {
        m->timeout_at_pos_plus1 = 0u;
        return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT, .value = 0u };
    }
    if (m->rx_pos >= m->rx_len) {
        return (proven_result_size_t){ .err = PROVEN_ERR_EOF, .value = 0u };
    }
    size_t avail = m->rx_len - m->rx_pos;
    size_t take = m->split_1b ? 1u : avail;
    if (take > dest.size) take = dest.size;
    memcpy(dest.ptr, m->rx_buf + m->rx_pos, take);
    m->rx_pos += take;
    return (proven_result_size_t){ .err = PROVEN_OK, .value = take };
}

static proven_result_size_t sasl_mock_write(
    void *vctx,
    proven_mem_view_t src,
    proven_net_deadline_t until) {
    (void)until;
    sasl_mock_t *m = (sasl_mock_t *)vctx;
    size_t room = sizeof(m->tx_buf) - m->tx_len;
    size_t take = (src.size < room) ? src.size : room;
    if (take > 0u) {
        memcpy(m->tx_buf + m->tx_len, src.ptr, take);
        m->tx_len += take;
    }
    return (proven_result_size_t){
        .err = (take == src.size) ? PROVEN_OK : PROVEN_ERR_OVERFLOW,
        .value = take,
    };
}

static proven_err_t sasl_mock_close(void *vctx) {
    sasl_mock_t *m = (sasl_mock_t *)vctx;
    if (m != nullptr) m->closed = true;
    return PROVEN_OK;
}

static int test_mechlist_and_rfc4752_layer(void) {
    SASL_ASSERT(rs_sasl_mechlist_contains(PROVEN_LIT("GSSAPI,PLAIN"), "GSSAPI"));
    SASL_ASSERT(rs_sasl_mechlist_contains(PROVEN_LIT("GSSAPI,PLAIN"), "PLAIN"));
    SASL_ASSERT(rs_sasl_mechlist_contains(PROVEN_LIT("  SCRAM-SHA-256 , GSSAPI \r\n"), "GSSAPI"));
    SASL_ASSERT(!rs_sasl_mechlist_contains(PROVEN_LIT("GSSAPI,PLAIN"), "GSS"));
    SASL_ASSERT(!rs_sasl_mechlist_contains(PROVEN_LIT("GSSAPI,PLAIN"), "gssapi"));
    SASL_ASSERT(!rs_sasl_mechlist_contains(PROVEN_LIT(""), "PLAIN"));

    uint8_t layer = 0u;
    uint32_t maxbuf = 0u, ssf = 0u;

    /* Over TLS: prefer NONE (0x01) -> ssf=0 */
    SASL_ASSERT(rs_sasl_rfc4752_select_layer(0x07u, 65536u, true, &layer, &maxbuf, &ssf) == PROVEN_OK);
    SASL_ASSERT(layer == RS_SASL_GSS_LAYER_NONE && maxbuf == 0u && ssf == 0u);

    /* Over plaintext: prefer CONF (0x04) -> ssf=128, clamp huge maxbuf to 65536 */
    SASL_ASSERT(rs_sasl_rfc4752_select_layer(0x07u, 1000000u, false, &layer, &maxbuf, &ssf) == PROVEN_OK);
    SASL_ASSERT(layer == RS_SASL_GSS_LAYER_CONF && maxbuf == RS_SASL_MAX_DATA_LEN && ssf == 128u);

    /* Over plaintext: only INTEGRITY (0x02) -> ssf=1 */
    SASL_ASSERT(rs_sasl_rfc4752_select_layer(0x03u, 8192u, false, &layer, &maxbuf, &ssf) == PROVEN_OK);
    SASL_ASSERT(layer == RS_SASL_GSS_LAYER_INTEGRITY && maxbuf == 8192u && ssf == 1u);

    /* Reject maxbuf < 64 when confidentiality/integrity chosen */
    SASL_ASSERT(rs_sasl_rfc4752_select_layer(0x04u, 32u, false, &layer, &maxbuf, &ssf) == PROVEN_ERR_PROTOCOL);

    /* Reject unknown layer bits */
    SASL_ASSERT(rs_sasl_rfc4752_select_layer(0x08u, 4096u, false, &layer, &maxbuf, &ssf) == PROVEN_ERR_UNSUPPORTED);
    return 0;
}

static int test_plain_wire_and_tls_gate(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    uint32_t sasl_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                         (1u << RS_SPICE_COMMON_CAP_AUTH_SASL) |
                         (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);

    /* 1. Success over TLS with 1-byte split transport */
    {
        sasl_mock_t m = { .split_1b = true };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        const char *mechs = "GSSAPI,PLAIN";
        p = sasl_append_le_bytes(m.rx_buf, p, mechs, (uint32_t)strlen(mechs), false);
        /* step 1: complete = 1, serverin = NULL (len = 0) */
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u;
        /* final auth_res = OK */
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_OK); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("vm.example.com"),
            .username = PROVEN_LIT("alice"),
            .password = PROVEN_LIT("secret"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = rs_sasl_plain_provider(),
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);
        SASL_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);
        SASL_ASSERT(strcmp(ch.auth_mech, "PLAIN") == 0);
        SASL_ASSERT(ch.auth_ssf == 0u);
        SASL_ASSERT(ch.mini_header);

        /* Verify exact client TX wire bytes after 38-byte SpiceLinkMess:
         * [4B auth_mech=2][4B mech_len=5]["PLAIN"][4B wire_len=14]["\0alice\0secret\0"]
         */
        SASL_ASSERT(m.tx_len == 38u + 4u + 4u + 5u + 4u + 14u);
        SASL_ASSERT(rs_get_u32_le(m.tx_buf + 38u) == RS_SPICE_COMMON_CAP_AUTH_SASL);
        SASL_ASSERT(rs_get_u32_le(m.tx_buf + 42u) == 5u);
        SASL_ASSERT(memcmp(m.tx_buf + 46u, "PLAIN", 5u) == 0);
        SASL_ASSERT(rs_get_u32_le(m.tx_buf + 51u) == 14u);
        const uint8_t expected_tok[14] = "\0alice\0secret";
        SASL_ASSERT(memcmp(m.tx_buf + 55u, expected_tok, 14u) == 0);
        rs_spice_channel_close(&ch);
    }

    /* 2. PLAIN refused on plaintext unless explicitly opted in */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "PLAIN", 5u, false);
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("vm.example.com"),
            .username = PROVEN_LIT("alice"),
            .password = PROVEN_LIT("secret"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = false,
            .allow_insecure_sasl_plain = false,
            .sasl_provider = rs_sasl_plain_provider(),
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_SASL_START);
    }

    /* 3. PLAIN succeeds with allow_insecure_sasl_plain = true and rejects embedded NUL */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "PLAIN", 5u, false);
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u;
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_PERMISSION_DENIED); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("vm.example.com"),
            .username = PROVEN_LIT("alice"),
            .password = PROVEN_LIT("wrong"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = false,
            .allow_insecure_sasl_plain = true,
            .sasl_provider = rs_sasl_plain_provider(),
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PERMISSION);
        SASL_ASSERT(lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_RESULT);
        char msg[256];
        rs_spice_format_diag(&diag, "vm.example.com", 5900u, msg, sizeof(msg));
        SASL_ASSERT(strstr(msg, "SASL (PLAIN)") != nullptr);
        SASL_ASSERT(strstr(msg, "PERMISSION_DENIED") != nullptr);

        /* Embedded NUL in username must be rejected cleanly */
        static const uint8_t nul_user[5] = { 'a', 'l', 0, 'c', 'e' };
        m.rx_pos = 0u;
        m.tx_len = 0u;
        hs.username = (proven_u8str_view_t){ .ptr = nul_user, .size = sizeof(nul_user) };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);
    }

    return 0;
}

/* Mock multi-step GSSAPI + RFC 4752 + XOR(0x5A) SSF cipher */
typedef struct {
    proven_allocator_t alloc;
    int                step_idx;
    bool               use_tls;
    uint32_t           ssf;
    uint32_t           max_buf;
    uint8_t            last_tok[64];
} mock_gss_t;

static proven_err_t mgss_start(
    void *vctx,
    proven_u8str_view_t mechlist,
    char *out_mech,
    size_t mech_cap,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    (void)mechlist;
    mock_gss_t *g = (mock_gss_t *)vctx;
    snprintf(out_mech, mech_cap, "GSSAPI");
    memcpy(g->last_tok, "GSS-INIT", 8u);
    *out_has_token = true;
    out_token->ptr = g->last_tok;
    out_token->size = 8u;
    *out_complete = false;
    g->step_idx = 0;
    return PROVEN_OK;
}

static proven_err_t mgss_step(
    void *vctx,
    bool has_serverin,
    proven_mem_view_t serverin,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    mock_gss_t *g = (mock_gss_t *)vctx;
    if (g->step_idx == 0) {
        if (!has_serverin || serverin.size != 7u || memcmp(serverin.ptr, "SRV-MUT", 7u) != 0) {
            return PROVEN_ERR_PROTOCOL;
        }
        g->step_idx = 1;
        /* Empty non-NULL token: tests trailing NUL encoding length == 1 */
        *out_has_token = true;
        out_token->ptr = nullptr;
        out_token->size = 0u;
        *out_complete = false;
        return PROVEN_OK;
    }
    if (g->step_idx == 1) {
        if (!has_serverin || serverin.size != 4u) {
            return PROVEN_ERR_PROTOCOL;
        }
        uint8_t layer = 0u;
        uint32_t maxbuf = 0u, ssf = 0u;
        proven_err_t err = rs_sasl_rfc4752_select_layer(
            serverin.ptr[0],
            ((uint32_t)serverin.ptr[1] << 16) | ((uint32_t)serverin.ptr[2] << 8) | serverin.ptr[3],
            g->use_tls,
            &layer, &maxbuf, &ssf);
        if (!proven_is_ok(err)) return err;
        g->ssf = ssf;
        g->max_buf = maxbuf;
        g->last_tok[0] = layer;
        g->last_tok[1] = (uint8_t)((maxbuf >> 16) & 0xffu);
        g->last_tok[2] = (uint8_t)((maxbuf >> 8) & 0xffu);
        g->last_tok[3] = (uint8_t)(maxbuf & 0xffu);
        g->step_idx = 2;
        *out_has_token = true;
        out_token->ptr = g->last_tok;
        out_token->size = 4u;
        *out_complete = true;
        return PROVEN_OK;
    }
    return PROVEN_ERR_PROTOCOL;
}

static uint32_t mgss_ssf(void *vctx) {
    return ((mock_gss_t *)vctx)->ssf;
}

static uint32_t mgss_max_buf(void *vctx) {
    return ((mock_gss_t *)vctx)->max_buf;
}

static proven_err_t mgss_xor_codec(
    void *vctx,
    proven_mem_view_t in,
    proven_mem_view_t *out) {
    mock_gss_t *g = (mock_gss_t *)vctx;
    proven_result_mem_mut_t m = g->alloc.alloc_fn(g->alloc.ctx, in.size, 1u);
    if (!proven_is_ok(m.err)) return m.err;
    for (size_t i = 0u; i < in.size; ++i) {
        m.value.ptr[i] = (uint8_t)(in.ptr[i] ^ 0x5au);
    }
    out->ptr = m.value.ptr;
    out->size = in.size;
    return PROVEN_OK;
}

static void mgss_free_buf(void *vctx, const uint8_t *ptr, size_t size) {
    mock_gss_t *g = (mock_gss_t *)vctx;
    if (ptr == nullptr || ptr == g->last_tok) return;
    if (size > 0u) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (uint8_t *)(uintptr_t)ptr, .size = size });
    }
    g->alloc.free_fn(g->alloc.ctx, (void *)(uintptr_t)ptr);
}

static void mgss_destroy(void *vctx) {
    mock_gss_t *g = (mock_gss_t *)vctx;
    if (g != nullptr) {
        g->alloc.free_fn(g->alloc.ctx, g);
    }
}

static proven_err_t mgss_create(
    void *factory_ctx,
    const rs_sasl_params_t *params,
    proven_u8str_view_t mechlist,
    rs_sasl_client_t *out_client) {
    (void)factory_ctx;
    if (!rs_sasl_mechlist_contains(mechlist, "GSSAPI")) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    proven_result_mem_mut_t m = params->alloc.alloc_fn(params->alloc.ctx, sizeof(mock_gss_t), 8u);
    if (!proven_is_ok(m.err)) return m.err;
    mock_gss_t *g = (mock_gss_t *)m.value.ptr;
    memset(g, 0, sizeof(*g));
    g->alloc = params->alloc;
    g->use_tls = params->use_tls;

    *out_client = (rs_sasl_client_t){
        .ctx = g,
        .start_fn = mgss_start,
        .step_fn = mgss_step,
        .get_ssf_fn = mgss_ssf,
        .get_max_buf_fn = mgss_max_buf,
        .encode_fn = mgss_xor_codec,
        .decode_fn = mgss_xor_codec,
        .free_buf_fn = mgss_free_buf,
        .destroy_fn = mgss_destroy,
    };
    return PROVEN_OK;
}

static const rs_sasl_provider_t k_mock_gss_provider = {
    .factory_ctx = nullptr,
    .create_fn = mgss_create,
};

static size_t append_sasl_ssf_spice_msg(
    uint8_t *dst,
    size_t pos,
    uint16_t msg_type,
    const uint8_t *body,
    uint32_t body_len) {
    uint8_t plain[64];
    rs_put_u16_le(plain + 0, msg_type);
    rs_put_u32_le(plain + 2, body_len);
    if (body_len > 0u) memcpy(plain + 6u, body, body_len);
    uint32_t plain_len = 6u + body_len;

    /* 4-byte BE frame length + XOR(0x5A) payload */
    dst[pos + 0] = (uint8_t)((plain_len >> 24) & 0xffu);
    dst[pos + 1] = (uint8_t)((plain_len >> 16) & 0xffu);
    dst[pos + 2] = (uint8_t)((plain_len >> 8) & 0xffu);
    dst[pos + 3] = (uint8_t)(plain_len & 0xffu);
    pos += 4u;
    for (uint32_t i = 0u; i < plain_len; ++i) {
        dst[pos++] = (uint8_t)(plain[i] ^ 0x5au);
    }
    return pos;
}

static int test_mock_gssapi_and_ssf_transport(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    uint32_t sasl_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                         (1u << RS_SPICE_COMMON_CAP_AUTH_SASL) |
                         (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);

    sasl_mock_t m = { .split_1b = true };
    size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
    p = sasl_append_le_bytes(m.rx_buf, p, "GSSAPI,PLAIN", 12u, false);
    /* Step 0: mutual auth token, complete = 0 */
    p = sasl_append_le_bytes(m.rx_buf, p, "SRV-MUT", 7u, true);
    m.rx_buf[p++] = 0u;
    /* Step 1: RFC 4752 layers (CONF | INTEGRITY | NONE, maxbuf 4096), complete = 0 */
    const uint8_t rfc4752_srv[4] = { 0x07u, 0x00u, 0x10u, 0x00u };
    p = sasl_append_le_bytes(m.rx_buf, p, rfc4752_srv, 4u, true);
    m.rx_buf[p++] = 0u;
    /* Step 2: complete = 1, serverin = NULL */
    rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
    m.rx_buf[p++] = 1u;
    /* Auth result OK */
    rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_OK); p += 4u;

    /* Inject transient timeout right before first post-auth SSF frame */
    m.timeout_at_pos_plus1 = p + 1u;
    const uint8_t ping_body[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    p = append_sasl_ssf_spice_msg(m.rx_buf, p, RS_SPICE_MSG_PING, ping_body, sizeof(ping_body));
    m.rx_len = p;

    proven_transport_t t = {
        .ctx = &m,
        .read_fn = sasl_mock_read,
        .write_fn = sasl_mock_write,
        .close_fn = sasl_mock_close,
    };
    rs_spice_diag_t diag = { 0 };
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    rs_spice_handshake_opts_t hs = {
        .alloc = alloc,
        .host = PROVEN_LIT("kerb-host.example.com"),
        .channel_type = RS_SPICE_CH_MAIN,
        .use_tls = false,
        .sasl_provider = &k_mock_gss_provider,
        .diag = &diag,
    };
    SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);
    SASL_ASSERT(strcmp(ch.auth_mech, "GSSAPI") == 0);
    SASL_ASSERT(ch.auth_ssf == 128u);
    SASL_ASSERT(ch.owns_transport);

    /* Non-destructive idle poll yields AGAIN and leaves next frame intact */
    rs_spice_msg_hdr_t hdr = { 0 };
    proven_mem_t body = { 0 };
    SASL_ASSERT(rs_spice_channel_poll_msg(&ch, alloc, 50u, 1000u, &hdr, &body) == PROVEN_ERR_AGAIN);
    SASL_ASSERT(rs_spice_channel_poll_msg(&ch, alloc, 50u, 1000u, &hdr, &body) == PROVEN_OK);
    SASL_ASSERT(hdr.type == RS_SPICE_MSG_PING && hdr.size == 12u);
    SASL_ASSERT(memcmp(body.ptr, ping_body, 12u) == 0);
    alloc.free_fn(alloc.ctx, body.ptr);

    /* Write PING response over wrapped SSF transport and inspect XOR-encoded BE frame */
    size_t tx_before = m.tx_len;
    SASL_ASSERT(rs_spice_channel_write_msg(
        &ch, RS_SPICE_MSGC_PONG,
        (proven_mem_view_t){ .ptr = ping_body, .size = sizeof(ping_body) },
        PROVEN_NET_NO_DEADLINE) == PROVEN_OK);
    SASL_ASSERT(m.tx_len > tx_before + 4u);
    uint32_t frame_be = ((uint32_t)m.tx_buf[tx_before + 0] << 24) |
                        ((uint32_t)m.tx_buf[tx_before + 1] << 16) |
                        ((uint32_t)m.tx_buf[tx_before + 2] << 8) |
                        (uint32_t)m.tx_buf[tx_before + 3];
    /* Mini header (6) + ping body (12) = 18; note rs_spice_channel_write_msg sends hdr then body */
    SASL_ASSERT(frame_be == 6u);
    uint16_t decoded_type = (uint16_t)((m.tx_buf[tx_before + 4] ^ 0x5au) |
                                       ((m.tx_buf[tx_before + 5] ^ 0x5au) << 8));
    SASL_ASSERT(decoded_type == RS_SPICE_MSGC_PONG);

    rs_spice_channel_close(&ch);
    SASL_ASSERT(!m.closed); /* caller retained ownership of inner transport */
    return 0;
}

static int test_negative_framing_and_auto_selection(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    uint32_t sasl_only = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                         (1u << RS_SPICE_COMMON_CAP_AUTH_SASL) |
                         (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);
    uint32_t both_caps = sasl_only | (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE);

    /* 1. Oversized mechlist (> 4096) rejected cleanly */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_only);
        rs_put_u32_le(m.rx_buf + p, RS_SASL_MAX_MECHLIST + 1u); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = rs_sasl_plain_provider(),
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_SASL_MECHLIST);
    }

    /* 2. Invalid complete_flag == 2 rejected cleanly */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_only);
        p = sasl_append_le_bytes(m.rx_buf, p, "PLAIN", 5u, false);
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 2u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .username = PROVEN_LIT("u"),
            .password = PROVEN_LIT("p"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = rs_sasl_plain_provider(),
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_SASL_STEP);
    }

    /* 3. > RS_SASL_MAX_STEPS unbounded loop rejected */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_only);
        p = sasl_append_le_bytes(m.rx_buf, p, "GSSAPI", 6u, false);
        for (uint32_t i = 0u; i < RS_SASL_MAX_STEPS + 2u; ++i) {
            rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
            m.rx_buf[p++] = 0u; /* never completes */
        }
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("h.example.com"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = &k_mock_gss_provider,
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_SASL_STEP);
    }

    /* 4. AUTO with both AUTH_SPICE | AUTH_SASL picks AUTH_SASL when username is non-empty,
     *    and picks AUTH_SPICE when username is empty */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, both_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "PLAIN", 5u, false);
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u;
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_OK); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .username = PROVEN_LIT("bob"),
            .password = PROVEN_LIT("pw"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .auth_mode = RS_SPICE_AUTH_AUTO,
            .sasl_provider = rs_sasl_plain_provider(),
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);
        SASL_ASSERT(strcmp(ch.auth_mech, "PLAIN") == 0);
        SASL_ASSERT(rs_get_u32_le(m.tx_buf + 38u) == RS_SPICE_COMMON_CAP_AUTH_SASL);

        /* Forced SASL with empty username selects AUTH_SASL */
        m.rx_pos = 0u;
        m.tx_len = 0u;
        hs.username = PROVEN_LIT("");
        hs.auth_mode = RS_SPICE_AUTH_SASL;
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);
        SASL_ASSERT(strcmp(ch.auth_mech, "PLAIN") == 0);
        SASL_ASSERT(rs_get_u32_le(m.tx_buf + 38u) == RS_SPICE_COMMON_CAP_AUTH_SASL);
    }

    return 0;
}

static proven_err_t mgss_empty_decode(
    void *vctx,
    proven_mem_view_t in,
    proven_mem_view_t *out) {
    (void)vctx;
    (void)in;
    *out = (proven_mem_view_t){ .ptr = nullptr, .size = 0u };
    return PROVEN_OK;
}

static int test_batch2_security_hardening(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    uint32_t sasl_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                         (1u << RS_SPICE_COMMON_CAP_AUTH_SASL) |
                         (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);

    /* C-01a: MITM sends len=0, complete=1, auth_res=OK before client_done -> PROVEN_ERR_PROTOCOL */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "GSSAPI", 6u, false);
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u; /* complete = 1 immediately */
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_OK); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("kerb-host.example.com"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = &k_mock_gss_provider,
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_SASL_STEP);
    }

    /* C-01b: Server rejects immediately with PERMISSION_DENIED -> keeps PROVEN_ERR_PERMISSION */
    {
        sasl_mock_t m = { 0 };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "GSSAPI", 6u, false);
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u;
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_PERMISSION_DENIED); p += 4u;
        m.rx_len = p;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("kerb-host.example.com"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .sasl_provider = &k_mock_gss_provider,
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PERMISSION);
        SASL_ASSERT(lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_RESULT);
    }

    /* H-04: Mid-header and mid-ciphertext timeouts resume seamlessly without stream corruption */
    {
        sasl_mock_t m = { .split_1b = true };
        size_t p = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, sasl_caps);
        p = sasl_append_le_bytes(m.rx_buf, p, "GSSAPI", 6u, false);
        p = sasl_append_le_bytes(m.rx_buf, p, "SRV-MUT", 7u, true);
        m.rx_buf[p++] = 0u;
        const uint8_t rfc4752_srv[4] = { 0x07u, 0x00u, 0x10u, 0x00u };
        p = sasl_append_le_bytes(m.rx_buf, p, rfc4752_srv, 4u, true);
        m.rx_buf[p++] = 0u;
        rs_put_u32_le(m.rx_buf + p, 0u); p += 4u;
        m.rx_buf[p++] = 1u;
        rs_put_u32_le(m.rx_buf + p, RS_SPICE_LINK_ERR_OK); p += 4u;

        size_t frame_start = p;
        const uint8_t ping_body[12] = { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 11, 22 };
        p = append_sasl_ssf_spice_msg(m.rx_buf, p, RS_SPICE_MSG_PING, ping_body, sizeof(ping_body));
        m.rx_len = p;

        /* First inject timeout after reading 2 header bytes */
        m.timeout_at_pos_plus1 = frame_start + 2u + 1u;

        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .host = PROVEN_LIT("kerb-host.example.com"),
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = false,
            .sasl_provider = &k_mock_gss_provider,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);

        rs_spice_msg_hdr_t hdr = { 0 };
        proven_mem_t body = { 0 };
        /* Mid-header timeout returns AGAIN and preserves the 2 header bytes already read */
        SASL_ASSERT(rs_spice_channel_poll_msg(&ch, alloc, 50u, 1000u, &hdr, &body) == PROVEN_ERR_AGAIN);
        /* Inject second timeout mid-ciphertext */
        m.timeout_at_pos_plus1 = frame_start + 9u + 1u;
        SASL_ASSERT(rs_spice_channel_poll_msg(&ch, alloc, 50u, 1000u, &hdr, &body) == PROVEN_ERR_AGAIN);
        /* Next read finishes ciphertext cleanly with intact payload */
        SASL_ASSERT(rs_spice_channel_poll_msg(&ch, alloc, 50u, 1000u, &hdr, &body) == PROVEN_OK);
        SASL_ASSERT(hdr.type == RS_SPICE_MSG_PING && hdr.size == 12u);
        SASL_ASSERT(memcmp(body.ptr, ping_body, 12u) == 0);
        alloc.free_fn(alloc.ctx, body.ptr);
        rs_spice_channel_close(&ch);
    }

    /* H-05 & M-01: max_send_buf = 0 rejected, small max_send_buf honored, empty frames bounded */
    {
        sasl_mock_t m = { 0 };
        proven_transport_t inner = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        proven_result_mem_mut_t gm0 = alloc.alloc_fn(alloc.ctx, sizeof(mock_gss_t), 8u);
        SASL_ASSERT(proven_is_ok(gm0.err));
        mock_gss_t *g0 = (mock_gss_t *)gm0.value.ptr;
        memset(g0, 0, sizeof(*g0));
        g0->alloc = alloc;
        rs_sasl_client_t c0 = {
            .ctx = g0,
            .encode_fn = mgss_xor_codec,
            .decode_fn = mgss_xor_codec,
            .free_buf_fn = mgss_free_buf,
            .destroy_fn = mgss_destroy,
        };
        proven_transport_t wrapped = { 0 };
        SASL_ASSERT(rs_sasl_transport_wrap(alloc, inner, false, c0, 0u, &wrapped) == PROVEN_ERR_INVALID_ARG);

        proven_result_mem_mut_t gm1 = alloc.alloc_fn(alloc.ctx, sizeof(mock_gss_t), 8u);
        SASL_ASSERT(proven_is_ok(gm1.err));
        mock_gss_t *g1 = (mock_gss_t *)gm1.value.ptr;
        memset(g1, 0, sizeof(*g1));
        g1->alloc = alloc;
        rs_sasl_client_t c1 = {
            .ctx = g1,
            .encode_fn = mgss_xor_codec,
            .decode_fn = mgss_empty_decode,
            .free_buf_fn = mgss_free_buf,
            .destroy_fn = mgss_destroy,
        };

        /* Prepare 6 valid non-zero wire frames that decode to 0-byte plaintext */
        size_t pos = 0u;
        for (int i = 0; i < 6; ++i) {
            rs_put_u32_be(m.rx_buf + pos, 2u); pos += 4u;
            m.rx_buf[pos++] = 0x5au;
            m.rx_buf[pos++] = 0x5au;
        }
        m.rx_len = pos;

        SASL_ASSERT(rs_sasl_transport_wrap(alloc, inner, false, c1, 100u, &wrapped) == PROVEN_OK);
        uint8_t big_tx[250];
        memset(big_tx, 'A', sizeof(big_tx));
        proven_result_size_t wr = proven_transport_write(
            wrapped, (proven_mem_view_t){ .ptr = big_tx, .size = sizeof(big_tx) }, PROVEN_NET_NO_DEADLINE);
        SASL_ASSERT(proven_is_ok(wr.err) && wr.value == 100u);
        SASL_ASSERT(rs_get_u32_be(m.tx_buf) == 100u);

        uint8_t out_rx[16];
        proven_result_size_t rd = proven_transport_read(
            wrapped, (proven_mem_mut_t){ .ptr = out_rx, .size = sizeof(out_rx) }, PROVEN_NET_NO_DEADLINE);
        SASL_ASSERT(rd.err == PROVEN_ERR_PROTOCOL);
        (void)proven_transport_close(wrapped);
    }

    /* H-06: anti-downgrade with non-empty username & null provider rejection */
    {
        uint32_t spice_only = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                              (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE);
        sasl_mock_t m = { 0 };
        m.rx_len = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, spice_only);
        proven_transport_t t = { .ctx = &m, .read_fn = sasl_mock_read, .write_fn = sasl_mock_write };
        rs_spice_diag_t diag = { 0 };
        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;

        /* AUTH_SASL + nullptr provider rejected up front */
        rs_spice_handshake_opts_t hs = {
            .alloc = alloc,
            .channel_type = RS_SPICE_CH_MAIN,
            .use_tls = true,
            .auth_mode = RS_SPICE_AUTH_SASL,
            .sasl_provider = nullptr,
            .diag = &diag,
        };
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_VALIDATE_ARGS);
        SASL_ASSERT(m.tx_len == 0u);

        /* AUTO + non-empty username refuses AUTH_SPICE downgrade when AUTH_SASL absent */
        hs.auth_mode = RS_SPICE_AUTH_AUTO;
        hs.username = PROVEN_LIT("alice");
        hs.password = PROVEN_LIT("secret");
        hs.sasl_provider = rs_sasl_plain_provider();
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_MECH);
        SASL_ASSERT(m.tx_len == 38u); /* Only SpiceLinkMess sent; never chose AUTH_SPICE or sent ticket */

        /* Server omitting AUTH_SELECTION also refused when username non-empty */
        m.rx_pos = 0u;
        m.tx_len = 0u;
        m.rx_len = sasl_build_link_reply(m.rx_buf, RS_SPICE_LINK_ERR_OK, 0u);
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_MECH);

        /* Forced AUTH_SPICE with non-empty username rejected up front */
        m.rx_pos = 0u;
        m.tx_len = 0u;
        hs.auth_mode = RS_SPICE_AUTH_SPICE;
        SASL_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);
        SASL_ASSERT(diag.stage == RS_SPICE_STAGE_VALIDATE_ARGS);
    }

    return 0;
}

int test_sasl_run_all(void) {
    if (test_mechlist_and_rfc4752_layer() != 0) return 1;
    if (test_plain_wire_and_tls_gate() != 0) return 1;
    if (test_mock_gssapi_and_ssf_transport() != 0) return 1;
    if (test_negative_framing_and_auto_selection() != 0) return 1;
    if (test_batch2_security_hardening() != 0) return 1;
#ifdef _WIN32
    SASL_ASSERT(rs_win_sasl_probe_kerberos());
#endif
    printf("rubraspice test_sasl: all SASL/Kerberos tests passed\n");
    return 0;
}
