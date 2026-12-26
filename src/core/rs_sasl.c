/* SPDX-License-Identifier: MIT */
#include "rs_sasl.h"

#include "rs_spice_conn_internal.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

static bool rs_sasl_is_trim_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0';
}

bool rs_sasl_mechlist_contains(proven_u8str_view_t mechlist, const char *mech) {
    if (mechlist.ptr == nullptr || mechlist.size == 0u || mech == nullptr || mech[0] == '\0') {
        return false;
    }
    size_t target_len = strlen(mech);
    const char *p = (const char *)mechlist.ptr;
    size_t i = 0u;

    while (i < mechlist.size) {
        size_t start = i;
        while (i < mechlist.size && p[i] != ',') {
            ++i;
        }
        size_t end = i;
        if (i < mechlist.size && p[i] == ',') {
            ++i;
        }

        while (start < end && rs_sasl_is_trim_ws(p[start])) {
            ++start;
        }
        while (end > start && rs_sasl_is_trim_ws(p[end - 1u])) {
            --end;
        }

        size_t tok_len = end - start;
        if (tok_len == target_len && memcmp(p + start, mech, target_len) == 0) {
            return true;
        }
    }
    return false;
}

proven_err_t rs_sasl_rfc4752_select_layer(
    uint8_t srv_layers,
    uint32_t srv_maxbuf,
    bool use_tls,
    uint8_t *out_layer,
    uint32_t *out_maxbuf,
    uint32_t *out_ssf) {
    if (out_layer == nullptr || out_maxbuf == nullptr || out_ssf == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    uint8_t chosen = 0u;
    uint32_t ssf = 0u;
    if (use_tls) {
        if ((srv_layers & RS_SASL_GSS_LAYER_NONE) != 0u) {
            chosen = RS_SASL_GSS_LAYER_NONE;
            ssf = 0u;
        } else if ((srv_layers & RS_SASL_GSS_LAYER_CONF) != 0u) {
            chosen = RS_SASL_GSS_LAYER_CONF;
            ssf = 128u;
        } else if ((srv_layers & RS_SASL_GSS_LAYER_INTEGRITY) != 0u) {
            chosen = RS_SASL_GSS_LAYER_INTEGRITY;
            ssf = 1u;
        }
    } else {
        if ((srv_layers & RS_SASL_GSS_LAYER_CONF) != 0u) {
            chosen = RS_SASL_GSS_LAYER_CONF;
            ssf = 128u;
        } else if ((srv_layers & RS_SASL_GSS_LAYER_INTEGRITY) != 0u) {
            chosen = RS_SASL_GSS_LAYER_INTEGRITY;
            ssf = 1u;
        } else if ((srv_layers & RS_SASL_GSS_LAYER_NONE) != 0u) {
            chosen = RS_SASL_GSS_LAYER_NONE;
            ssf = 0u;
        }
    }

    if (chosen == 0u) {
        return PROVEN_ERR_UNSUPPORTED;
    }

    if (chosen == RS_SASL_GSS_LAYER_NONE) {
        *out_maxbuf = 0u;
    } else {
        if (srv_maxbuf < 64u) {
            return PROVEN_ERR_PROTOCOL;
        }
        *out_maxbuf = (srv_maxbuf > RS_SASL_MAX_DATA_LEN) ? RS_SASL_MAX_DATA_LEN : srv_maxbuf;
    }
    *out_layer = chosen;
    *out_ssf = ssf;
    return PROVEN_OK;
}

/* -------------------------------------------------------------------------- */
/* Built-in RFC 4616 SASL PLAIN provider                                      */
/* -------------------------------------------------------------------------- */

typedef struct {
    proven_allocator_t alloc;
    uint8_t           *token;
    size_t             token_len;
    bool               started;
} rs_plain_ctx_t;

static bool rs_mem_has_nul(proven_u8str_view_t v) {
    if (v.size == 0u || v.ptr == nullptr) return false;
    return memchr(v.ptr, 0, v.size) != nullptr;
}

static proven_err_t rs_plain_start(
    void *vctx,
    proven_u8str_view_t mechlist,
    char *out_mech,
    size_t mech_cap,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    (void)mechlist;
    rs_plain_ctx_t *ctx = (rs_plain_ctx_t *)vctx;
    if (ctx == nullptr || out_mech == nullptr || mech_cap < 6u ||
        out_has_token == nullptr || out_token == nullptr || out_complete == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (ctx->started || ctx->token == nullptr) {
        return PROVEN_ERR_INVALID_STATE;
    }
    snprintf(out_mech, mech_cap, "PLAIN");
    out_mech[mech_cap - 1u] = '\0';

    *out_has_token = true;
    out_token->ptr = ctx->token;
    out_token->size = ctx->token_len;
    *out_complete = true;
    ctx->started = true;
    return PROVEN_OK;
}

static proven_err_t rs_plain_step(
    void *vctx,
    bool has_serverin,
    proven_mem_view_t serverin,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    (void)vctx;
    if (out_has_token == nullptr || out_token == nullptr || out_complete == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    /* PLAIN is single-round-trip; extra server challenge data violates RFC 4616. */
    if (has_serverin && serverin.size > 0u) {
        return PROVEN_ERR_PROTOCOL;
    }
    *out_has_token = false;
    *out_token = (proven_mem_view_t){ 0 };
    *out_complete = true;
    return PROVEN_OK;
}

static uint32_t rs_plain_get_ssf(void *vctx) {
    (void)vctx;
    return 0u;
}

static uint32_t rs_plain_get_max_buf(void *vctx) {
    (void)vctx;
    return 0u;
}

static void rs_plain_free_buf(void *vctx, const uint8_t *ptr, size_t size) {
    rs_plain_ctx_t *ctx = (rs_plain_ctx_t *)vctx;
    if (ctx == nullptr || ptr == nullptr) return;
    (void)size;
    if (ptr == ctx->token && ctx->token != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = ctx->token, .size = ctx->token_len });
        ctx->alloc.free_fn(ctx->alloc.ctx, ctx->token);
        ctx->token = nullptr;
        ctx->token_len = 0u;
    }
}

static void rs_plain_destroy(void *vctx) {
    rs_plain_ctx_t *ctx = (rs_plain_ctx_t *)vctx;
    if (ctx == nullptr) return;
    proven_allocator_t alloc = ctx->alloc;
    if (ctx->token != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = ctx->token, .size = ctx->token_len });
        alloc.free_fn(alloc.ctx, ctx->token);
        ctx->token = nullptr;
        ctx->token_len = 0u;
    }
    alloc.free_fn(alloc.ctx, ctx);
}

static proven_err_t rs_plain_create(
    void *factory_ctx,
    const rs_sasl_params_t *params,
    proven_u8str_view_t mechlist,
    rs_sasl_client_t *out_client) {
    (void)factory_ctx;
    if (params == nullptr || out_client == nullptr || !proven_alloc_is_valid(params->alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (!rs_sasl_mechlist_contains(mechlist, "PLAIN")) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (!params->use_tls && !params->allow_insecure_plain) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (params->username.size > RS_SASL_MAX_USERNAME_LEN ||
        params->password.size > RS_SASL_MAX_PASSWORD_LEN ||
        (params->username.size > 0u && params->username.ptr == nullptr) ||
        (params->password.size > 0u && params->password.ptr == nullptr)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (rs_mem_has_nul(params->username) || rs_mem_has_nul(params->password)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t tok_len = 0u;
    if (PROVEN_CKD_ADD(&tok_len, 2u, params->username.size) ||
        PROVEN_CKD_ADD(&tok_len, tok_len, params->password.size)) {
        return PROVEN_ERR_OVERFLOW;
    }
    if (tok_len > RS_SASL_MAX_DATA_LEN) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    proven_result_mem_mut_t cmem = params->alloc.alloc_fn(params->alloc.ctx, sizeof(rs_plain_ctx_t), 8u);
    if (!proven_is_ok(cmem.err)) return cmem.err;
    rs_plain_ctx_t *ctx = (rs_plain_ctx_t *)cmem.value.ptr;
    memset(ctx, 0, sizeof(*ctx));
    ctx->alloc = params->alloc;

    proven_result_mem_mut_t tmem = params->alloc.alloc_fn(params->alloc.ctx, tok_len, 1u);
    if (!proven_is_ok(tmem.err)) {
        params->alloc.free_fn(params->alloc.ctx, ctx);
        return tmem.err;
    }

    uint8_t *dst = tmem.value.ptr;
    dst[0] = 0u; /* empty authzid */
    if (params->username.size > 0u) {
        memcpy(dst + 1u, params->username.ptr, params->username.size);
    }
    dst[1u + params->username.size] = 0u;
    if (params->password.size > 0u) {
        memcpy(dst + 2u + params->username.size, params->password.ptr, params->password.size);
    }
    ctx->token = dst;
    ctx->token_len = tok_len;

    *out_client = (rs_sasl_client_t){
        .ctx = ctx,
        .start_fn = rs_plain_start,
        .step_fn = rs_plain_step,
        .get_ssf_fn = rs_plain_get_ssf,
        .get_max_buf_fn = rs_plain_get_max_buf,
        .encode_fn = nullptr,
        .decode_fn = nullptr,
        .free_buf_fn = rs_plain_free_buf,
        .destroy_fn = rs_plain_destroy,
    };
    return PROVEN_OK;
}

static const rs_sasl_provider_t k_plain_provider = {
    .factory_ctx = nullptr,
    .create_fn = rs_plain_create,
};

const rs_sasl_provider_t *rs_sasl_plain_provider(void) {
    return &k_plain_provider;
}

/* -------------------------------------------------------------------------- */
/* RFC 4422 section 3.7 4-byte BE SASL Security Layer Transport Wrapper       */
/* -------------------------------------------------------------------------- */

typedef struct {
    proven_allocator_t alloc;
    proven_transport_t inner;
    bool               owns_inner;
    rs_sasl_client_t   client;
    uint32_t           max_send_buf;

    uint8_t           *pt_buf;
    size_t             pt_cap;
    size_t             pt_len;
    size_t             pt_off;

    uint8_t           *ct_buf;
    size_t             ct_cap;

    uint8_t            hdr_buf[4];
    size_t             hdr_got;
    uint32_t           ct_need;
    size_t             ct_got;
} rs_sasl_wrap_t;

static proven_net_deadline_t rs_sasl_frame_finish_deadline(proven_net_deadline_t caller_until) {
    if (caller_until == PROVEN_NET_NO_DEADLINE) {
        return caller_until;
    }
    proven_net_deadline_t floor_dl = proven_net_deadline_in(3000u);
    return (caller_until > floor_dl) ? caller_until : floor_dl;
}

static proven_err_t rs_sasl_ensure_buf(
    proven_allocator_t alloc,
    uint8_t **buf,
    size_t *cap,
    size_t needed) {
    if (needed <= *cap) return PROVEN_OK;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, needed, 16u);
    if (!proven_is_ok(m.err)) return m.err;
    if (*buf != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = *buf, .size = *cap });
        alloc.free_fn(alloc.ctx, *buf);
    }
    *buf = m.value.ptr;
    *cap = needed;
    return PROVEN_OK;
}

static void rs_sasl_client_free_buf(const rs_sasl_client_t *c, proven_mem_view_t v) {
    if (c != nullptr && c->free_buf_fn != nullptr && v.ptr != nullptr) {
        c->free_buf_fn(c->ctx, v.ptr, v.size);
    }
}

static void rs_sasl_client_destroy(rs_sasl_client_t *c) {
    if (c != nullptr && c->destroy_fn != nullptr) {
        c->destroy_fn(c->ctx);
    }
    if (c != nullptr) {
        *c = (rs_sasl_client_t){ 0 };
    }
}

static proven_result_size_t rs_sasl_wrap_read(
    void *vctx,
    proven_mem_mut_t dest,
    proven_net_deadline_t until) {
    rs_sasl_wrap_t *w = (rs_sasl_wrap_t *)vctx;
    if (w == nullptr || dest.size == 0u || dest.ptr == nullptr) {
        return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    }

    unsigned empty_frames = 0u;
    for (;;) {
        if (w->pt_off < w->pt_len) {
            size_t avail = w->pt_len - w->pt_off;
            size_t copy = (avail < dest.size) ? avail : dest.size;
            memcpy(dest.ptr, w->pt_buf + w->pt_off, copy);
            w->pt_off += copy;
            if (w->pt_off == w->pt_len) {
                w->pt_off = 0u;
                w->pt_len = 0u;
            }
            return (proven_result_size_t){ .err = PROVEN_OK, .value = copy };
        }

        while (w->hdr_got < sizeof(w->hdr_buf)) {
            proven_net_deadline_t dl = (w->hdr_got == 0u)
                ? until
                : rs_sasl_frame_finish_deadline(until);
            proven_result_size_t r = proven_transport_read(
                w->inner,
                (proven_mem_mut_t){
                    .ptr = w->hdr_buf + w->hdr_got,
                    .size = sizeof(w->hdr_buf) - w->hdr_got,
                },
                dl);
            if (!proven_is_ok(r.err)) {
                return (proven_result_size_t){ .err = r.err, .value = 0u };
            }
            if (r.value == 0u) {
                return (proven_result_size_t){ .err = PROVEN_ERR_EOF, .value = 0u };
            }
            w->hdr_got += r.value;
        }

        if (w->ct_need == 0u) {
            uint32_t frame_len = rs_get_u32_be(w->hdr_buf);
            if (frame_len == 0u) {
                w->hdr_got = 0u;
                return (proven_result_size_t){ .err = PROVEN_ERR_PROTOCOL, .value = 0u };
            }
            if (frame_len > RS_SASL_MAX_SSF_FRAME) {
                w->hdr_got = 0u;
                return (proven_result_size_t){ .err = PROVEN_ERR_OVERFLOW, .value = 0u };
            }

            proven_err_t err = rs_sasl_ensure_buf(w->alloc, &w->ct_buf, &w->ct_cap, frame_len);
            if (!proven_is_ok(err)) {
                return (proven_result_size_t){ .err = err, .value = 0u };
            }
            w->ct_need = frame_len;
            w->ct_got = 0u;
        }

        proven_net_deadline_t io_dl = rs_sasl_frame_finish_deadline(until);
        while (w->ct_got < (size_t)w->ct_need) {
            proven_result_size_t r = proven_transport_read(
                w->inner,
                (proven_mem_mut_t){
                    .ptr = w->ct_buf + w->ct_got,
                    .size = (size_t)w->ct_need - w->ct_got,
                },
                io_dl);
            if (!proven_is_ok(r.err)) {
                return (proven_result_size_t){ .err = r.err, .value = 0u };
            }
            if (r.value == 0u) {
                return (proven_result_size_t){ .err = PROVEN_ERR_EOF, .value = 0u };
            }
            w->ct_got += r.value;
        }

        uint32_t frame_len = w->ct_need;
        w->hdr_got = 0u;
        w->ct_need = 0u;
        w->ct_got = 0u;

        proven_mem_view_t pt_view = { 0 };
        proven_err_t err = w->client.decode_fn(
            w->client.ctx,
            (proven_mem_view_t){ .ptr = w->ct_buf, .size = frame_len },
            &pt_view);
        if (!proven_is_ok(err)) {
            rs_sasl_client_free_buf(&w->client, pt_view);
            return (proven_result_size_t){ .err = err, .value = 0u };
        }

        if (pt_view.size == 0u) {
            rs_sasl_client_free_buf(&w->client, pt_view);
            if (++empty_frames > 4u) {
                return (proven_result_size_t){ .err = PROVEN_ERR_PROTOCOL, .value = 0u };
            }
            continue;
        }
        if (pt_view.ptr == nullptr) {
            return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_FORMAT, .value = 0u };
        }

        size_t copy = (pt_view.size < dest.size) ? pt_view.size : dest.size;
        size_t rem = pt_view.size - copy;
        if (rem > 0u) {
            err = rs_sasl_ensure_buf(w->alloc, &w->pt_buf, &w->pt_cap, rem);
            if (!proven_is_ok(err)) {
                rs_sasl_client_free_buf(&w->client, pt_view);
                return (proven_result_size_t){ .err = err, .value = 0u };
            }
            memcpy(w->pt_buf, pt_view.ptr + copy, rem);
            w->pt_off = 0u;
            w->pt_len = rem;
        }
        memcpy(dest.ptr, pt_view.ptr, copy);
        rs_sasl_client_free_buf(&w->client, pt_view);
        return (proven_result_size_t){ .err = PROVEN_OK, .value = copy };
    }
}

static proven_result_size_t rs_sasl_wrap_write(
    void *vctx,
    proven_mem_view_t src,
    proven_net_deadline_t until) {
    rs_sasl_wrap_t *w = (rs_sasl_wrap_t *)vctx;
    if (w == nullptr || (src.size > 0u && src.ptr == nullptr)) {
        return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    }
    if (src.size == 0u) {
        return (proven_result_size_t){ .err = PROVEN_OK, .value = 0u };
    }

    size_t chunk = (src.size < (size_t)w->max_send_buf) ? src.size : (size_t)w->max_send_buf;
    proven_mem_view_t wrapped = { 0 };
    proven_err_t err = w->client.encode_fn(
        w->client.ctx,
        (proven_mem_view_t){ .ptr = src.ptr, .size = chunk },
        &wrapped);
    if (!proven_is_ok(err)) {
        rs_sasl_client_free_buf(&w->client, wrapped);
        return (proven_result_size_t){ .err = err, .value = 0u };
    }
    if (wrapped.size == 0u || wrapped.ptr == nullptr || wrapped.size > RS_SASL_MAX_SSF_FRAME) {
        rs_sasl_client_free_buf(&w->client, wrapped);
        return (proven_result_size_t){ .err = PROVEN_ERR_PROTOCOL, .value = 0u };
    }

    uint8_t len_hdr[4];
    rs_put_u32_be(len_hdr, (uint32_t)wrapped.size);
    err = rs_write_all(w->inner, len_hdr, sizeof(len_hdr), until);
    if (proven_is_ok(err)) {
        err = rs_write_all(w->inner, wrapped.ptr, wrapped.size, until);
    }
    rs_sasl_client_free_buf(&w->client, wrapped);
    if (!proven_is_ok(err)) {
        return (proven_result_size_t){ .err = err, .value = 0u };
    }
    return (proven_result_size_t){ .err = PROVEN_OK, .value = chunk };
}

static proven_err_t rs_sasl_wrap_shutdown(void *vctx) {
    rs_sasl_wrap_t *w = (rs_sasl_wrap_t *)vctx;
    if (w == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (w->owns_inner) {
        return proven_transport_shutdown(w->inner);
    }
    return PROVEN_OK;
}

static proven_err_t rs_sasl_wrap_close(void *vctx) {
    rs_sasl_wrap_t *w = (rs_sasl_wrap_t *)vctx;
    if (w == nullptr) return PROVEN_OK;

    proven_err_t inner_err = PROVEN_OK;
    if (w->owns_inner && proven_transport_is_valid(w->inner)) {
        inner_err = proven_transport_close(w->inner);
    }
    rs_sasl_client_destroy(&w->client);
    if (w->pt_buf != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = w->pt_buf, .size = w->pt_cap });
        w->alloc.free_fn(w->alloc.ctx, w->pt_buf);
    }
    if (w->ct_buf != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = w->ct_buf, .size = w->ct_cap });
        w->alloc.free_fn(w->alloc.ctx, w->ct_buf);
    }
    proven_allocator_t alloc = w->alloc;
    alloc.free_fn(alloc.ctx, w);
    return inner_err;
}

proven_err_t rs_sasl_transport_wrap(
    proven_allocator_t alloc,
    proven_transport_t inner,
    bool owns_inner,
    rs_sasl_client_t client,
    uint32_t max_send_buf,
    proven_transport_t *out_transport) {
    if (!proven_alloc_is_valid(alloc) || !proven_transport_is_valid(inner) ||
        client.encode_fn == nullptr || client.decode_fn == nullptr ||
        max_send_buf == 0u || out_transport == nullptr) {
        rs_sasl_client_destroy(&client);
        return PROVEN_ERR_INVALID_ARG;
    }

    uint32_t capped = (max_send_buf > 32768u) ? 32768u : max_send_buf;

    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_sasl_wrap_t), 16u);
    if (!proven_is_ok(m.err)) {
        rs_sasl_client_destroy(&client);
        return m.err;
    }
    rs_sasl_wrap_t *w = (rs_sasl_wrap_t *)m.value.ptr;
    memset(w, 0, sizeof(*w));
    w->alloc = alloc;
    w->inner = inner;
    w->owns_inner = owns_inner;
    w->client = client;
    w->max_send_buf = capped;

    *out_transport = (proven_transport_t){
        .ctx = w,
        .read_fn = rs_sasl_wrap_read,
        .write_fn = rs_sasl_wrap_write,
        .shutdown_fn = rs_sasl_wrap_shutdown,
        .close_fn = rs_sasl_wrap_close,
    };
    return PROVEN_OK;
}

/* -------------------------------------------------------------------------- */
/* SPICE RedLink AUTH_SASL handshake                                          */
/* -------------------------------------------------------------------------- */

static proven_err_t rs_sasl_write_clientout(
    proven_transport_t t,
    bool has_token,
    proven_mem_view_t token,
    proven_net_deadline_t until) {
    if (has_token && token.size > RS_SASL_MAX_DATA_LEN) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    if (has_token && token.size > 0u && token.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    uint8_t len_buf[4];
    if (!has_token) {
        rs_put_u32_le(len_buf, 0u);
        return rs_write_all(t, len_buf, sizeof(len_buf), until);
    }

    /* SPICE / RFB SASL appends 1 trailing NUL so empty token ("", len=1) differs from NULL (0). */
    rs_put_u32_le(len_buf, (uint32_t)(token.size + 1u));
    proven_err_t err = rs_write_all(t, len_buf, sizeof(len_buf), until);
    if (!proven_is_ok(err)) return err;
    if (token.size > 0u) {
        err = rs_write_all(t, token.ptr, token.size, until);
        if (!proven_is_ok(err)) return err;
    }
    uint8_t nul = 0u;
    return rs_write_all(t, &nul, 1u, until);
}

/* 1. The server's mechanisms: uint32 length (LE), then a comma-separated ASCII list. The caller frees `*out`. */
static proven_err_t rs_sasl_read_mechlist(
    proven_allocator_t alloc, proven_transport_t t, proven_net_deadline_t until, proven_mem_mut_t *out) {
    uint8_t u32_buf[4];
    proven_err_t err = rs_read_exact(t, u32_buf, sizeof(u32_buf), until);
    if (!proven_is_ok(err)) return err;
    uint32_t len = rs_get_u32_le(u32_buf);
    if (len == 0u || len > RS_SASL_MAX_MECHLIST) return PROVEN_ERR_PROTOCOL;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, (size_t)len + 1u, 1u);
    if (!proven_is_ok(m.err)) return m.err;
    err = rs_read_exact(t, m.value.ptr, len, until);
    if (!proven_is_ok(err)) {
        alloc.free_fn(alloc.ctx, m.value.ptr);
        return err;
    }
    m.value.ptr[len] = '\0';
    *out = (proven_mem_mut_t){ .ptr = m.value.ptr, .size = len };
    return PROVEN_OK;
}

/* 2, 3. Starts the mechanism and sends its name and first response (SPICE trailing-NUL convention). */
static proven_err_t rs_sasl_start(
    proven_transport_t t, const rs_sasl_client_t *client, proven_u8str_view_t mechlist, proven_net_deadline_t until,
    rs_sasl_result_t *out_res, char *out_mech, bool *client_done) {
    char name[RS_SASL_MAX_MECHNAME] = { 0 };
    bool has_tok = false;
    proven_mem_view_t tok = { 0 };
    proven_err_t err = client->start_fn(client->ctx, mechlist, name, sizeof(name), &has_tok, &tok, client_done);
    name[sizeof(name) - 1u] = '\0';
    size_t len = strlen(name);
    if (proven_is_ok(err) && len == 0u) err = PROVEN_ERR_PROTOCOL;
    if (proven_is_ok(err)) {
        size_t n = (len < sizeof(out_res->mech)) ? len : (sizeof(out_res->mech) - 1u);
        memcpy(out_res->mech, name, n);
        out_res->mech[n] = '\0';
        if (out_mech != nullptr) memcpy(out_mech, out_res->mech, n + 1u);
        uint8_t u32_buf[4];
        rs_put_u32_le(u32_buf, (uint32_t)len);
        err = rs_write_all(t, u32_buf, sizeof(u32_buf), until);
    }
    if (proven_is_ok(err)) err = rs_write_all(t, (const uint8_t *)name, len, until);
    if (proven_is_ok(err)) err = rs_sasl_write_clientout(t, has_tok, tok, until);
    rs_sasl_client_free_buf(client, tok);
    return err;
}

/* 4. Challenges and responses until the server says it is complete. `srv_buf` has RS_SASL_MAX_DATA_LEN + 1 bytes. */
static proven_err_t rs_sasl_steps(
    proven_transport_t t, const rs_sasl_client_t *client, uint8_t *srv_buf, proven_net_deadline_t until,
    bool *client_done) {
    for (uint32_t step = 0u; step < RS_SASL_MAX_STEPS; ++step) {
        uint8_t u32_buf[4];
        proven_err_t err = rs_read_exact(t, u32_buf, sizeof(u32_buf), until);
        if (!proven_is_ok(err)) return err;
        uint32_t wire_len = rs_get_u32_le(u32_buf);
        if (wire_len > RS_SASL_MAX_DATA_LEN + 1u) return PROVEN_ERR_OVERFLOW;
        if (wire_len > 0u) err = rs_read_exact(t, srv_buf, wire_len, until);
        uint8_t complete = 0u;
        if (proven_is_ok(err)) err = rs_read_exact(t, &complete, 1u, until);
        if (!proven_is_ok(err)) return err;
        if (complete > 1u) return PROVEN_ERR_PROTOCOL;

        bool has_srv = (wire_len > 0u);
        size_t srv_len = has_srv ? (size_t)(wire_len - 1u) : 0u;   /* without its trailing NUL */
        proven_mem_view_t srv = { .ptr = (srv_len > 0u) ? srv_buf : nullptr, .size = srv_len };
        bool has_tok = false;
        proven_mem_view_t tok = { 0 };

        if (complete == 1u) {
            if (*client_done || !has_srv) return PROVEN_OK;
            err = client->step_fn(client->ctx, true, srv, &has_tok, &tok, client_done);
            rs_sasl_client_free_buf(client, tok);
            if (!proven_is_ok(err)) return err;
            return (*client_done && !has_tok) ? PROVEN_OK : PROVEN_ERR_PROTOCOL;
        }
        if (*client_done) return PROVEN_ERR_PROTOCOL;

        err = client->step_fn(client->ctx, has_srv, srv, &has_tok, &tok, client_done);
        if (proven_is_ok(err)) err = rs_sasl_write_clientout(t, has_tok, tok, until);
        rs_sasl_client_free_buf(client, tok);
        if (!proven_is_ok(err)) return err;
    }
    return PROVEN_ERR_PROTOCOL;
}

proven_err_t rs_sasl_handshake(
    proven_allocator_t alloc,
    proven_transport_t t,
    bool owns_inner,
    const rs_sasl_provider_t *provider,
    const rs_sasl_params_t *params,
    proven_net_deadline_t until,
    rs_sasl_result_t *out_res,
    rs_spice_link_err_t *out_link_err,
    rs_sasl_stage_t *out_stage,
    char out_mech[32]) {
    if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_MECHLIST;
    if (out_mech != nullptr) out_mech[0] = '\0';
    if (out_res != nullptr) memset(out_res, 0, sizeof(*out_res));
    if (out_link_err != nullptr) *out_link_err = RS_SPICE_LINK_ERR_ERROR;

    if (!proven_alloc_is_valid(alloc) || !proven_transport_is_valid(t) ||
        provider == nullptr || provider->create_fn == nullptr ||
        params == nullptr || out_res == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    proven_mem_mut_t mechs = { 0 };
    proven_err_t err = rs_sasl_read_mechlist(alloc, t, until, &mechs);
    if (!proven_is_ok(err)) return err;

    if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_START;
    proven_u8str_view_t mechlist = { .ptr = mechs.ptr, .size = mechs.size };
    rs_sasl_client_t client = { 0 };
    uint8_t *srv_buf = nullptr;
    bool client_done = false;
    err = provider->create_fn(provider->factory_ctx, params, mechlist, &client);
    if (!proven_is_ok(err)) {   /* it made no client */
        alloc.free_fn(alloc.ctx, mechs.ptr);
        return err;
    }
    err = (client.start_fn == nullptr || client.step_fn == nullptr)
        ? PROVEN_ERR_INVALID_ARG
        : rs_sasl_start(t, &client, mechlist, until, out_res, out_mech, &client_done);
    alloc.free_fn(alloc.ctx, mechs.ptr);
    if (!proven_is_ok(err)) goto done;

    if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_STEP;
    proven_result_mem_mut_t srv_mem = alloc.alloc_fn(alloc.ctx, RS_SASL_MAX_DATA_LEN + 1u, 1u);
    err = srv_mem.err;
    if (!proven_is_ok(err)) goto done;
    srv_buf = srv_mem.value.ptr;
    memset(srv_buf, 0, RS_SASL_MAX_DATA_LEN + 1u);
    err = rs_sasl_steps(t, &client, srv_buf, until, &client_done);
    if (!proven_is_ok(err)) goto done;

    /* 5. The final 4-byte SPICE RedLink auth result */
    if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_RESULT;
    uint8_t u32_buf[4];
    err = rs_read_exact(t, u32_buf, sizeof(u32_buf), until);
    if (!proven_is_ok(err)) goto done;
    uint32_t auth_res = rs_get_u32_le(u32_buf);
    if (out_link_err != nullptr) *out_link_err = (rs_spice_link_err_t)auth_res;
    if (auth_res != RS_SPICE_LINK_ERR_OK) {
        err = PROVEN_ERR_PERMISSION;
        goto done;
    }
    if (!client_done) {
        if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_STEP;
        err = PROVEN_ERR_PROTOCOL;
        goto done;
    }

    /* 6. An RFC 4422 security layer when the mechanism negotiated one */
    out_res->ssf = (client.get_ssf_fn != nullptr) ? client.get_ssf_fn(client.ctx) : 0u;
    if (out_res->ssf > 0u) {
        if (out_stage != nullptr) *out_stage = RS_SASL_STAGE_LAYER;
        uint32_t max_buf = (client.get_max_buf_fn != nullptr) ? client.get_max_buf_fn(client.ctx) : 32768u;
        err = rs_sasl_transport_wrap(alloc, t, owns_inner, client, max_buf, &out_res->wrapped_transport);
        client = (rs_sasl_client_t){ 0 };   /* the wrapper owns it, or has destroyed it on failure */
        out_res->transport_wrapped = proven_is_ok(err);
    }

done:
    if (srv_buf != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = srv_buf, .size = RS_SASL_MAX_DATA_LEN + 1u });
        alloc.free_fn(alloc.ctx, srv_buf);
    }
    rs_sasl_client_destroy(&client);
    return err;
}
