/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define SECURITY_WIN32
#include <windows.h>
#include <security.h>

#include "win_sasl.h"
#include "proven/alloc_check.h"

#include <stdio.h>
#include <string.h>

typedef PSecurityFunctionTableW (SEC_ENTRY *rs_init_sec_iface_w_fn)(void);

typedef struct {
    HMODULE                   dll;
    PSecurityFunctionTableW   ft;
    bool                      ok;
} rs_sspi_api_t;

static INIT_ONCE g_sspi_once = INIT_ONCE_STATIC_INIT;
static rs_sspi_api_t g_sspi = { 0 };

static BOOL CALLBACK rs_sspi_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;

    HMODULE dll = LoadLibraryExW(L"secur32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dll == nullptr) {
        return TRUE;
    }

    union {
        FARPROC fp;
        rs_init_sec_iface_w_fn fn;
    } sym = { .fp = GetProcAddress(dll, "InitSecurityInterfaceW") };
    if (sym.fn == nullptr) {
        FreeLibrary(dll);
        return TRUE;
    }

    PSecurityFunctionTableW ft = sym.fn();
    if (ft == nullptr ||
        ft->AcquireCredentialsHandleW == nullptr ||
        ft->FreeCredentialsHandle == nullptr ||
        ft->InitializeSecurityContextW == nullptr ||
        ft->DeleteSecurityContext == nullptr ||
        ft->QueryContextAttributesW == nullptr ||
        ft->FreeContextBuffer == nullptr ||
        ft->QuerySecurityPackageInfoW == nullptr ||
        ft->EncryptMessage == nullptr ||
        ft->DecryptMessage == nullptr) {
        FreeLibrary(dll);
        return TRUE;
    }

    g_sspi.dll = dll;
    g_sspi.ft = ft;
    g_sspi.ok = true;
    return TRUE;
}

static bool rs_ensure_sspi(void) {
    (void)InitOnceExecuteOnce(&g_sspi_once, rs_sspi_init_cb, nullptr, nullptr);
    return g_sspi.ok;
}

bool rs_win_sasl_probe_kerberos(void) {
    if (!rs_ensure_sspi()) return false;
    PSecPkgInfoW pkg = nullptr;
    SECURITY_STATUS st = g_sspi.ft->QuerySecurityPackageInfoW((SEC_WCHAR *)L"Kerberos", &pkg);
    if (st != SEC_E_OK || pkg == nullptr) {
        if (pkg != nullptr) {
            (void)g_sspi.ft->FreeContextBuffer(pkg);
        }
        return false;
    }
    (void)g_sspi.ft->FreeContextBuffer(pkg);
    return true;
}

/* -------------------------------------------------------------------------- */
/* Windows SSPI Kerberos (GSSAPI, RFC 4752) SASL client                       */
/* -------------------------------------------------------------------------- */

typedef enum {
    RS_WIN_GSS_PHASE_AUTH = 0,
    RS_WIN_GSS_PHASE_SEC_LAYER,
    RS_WIN_GSS_PHASE_DONE,
} rs_win_gss_phase_t;

static const ULONG k_win_gss_req_ret_attrs =
    ISC_RET_MUTUAL_AUTH |
    ISC_RET_INTEGRITY |
    ISC_RET_REPLAY_DETECT |
    ISC_RET_SEQUENCE_DETECT;

static bool rs_win_view_has_nul(proven_u8str_view_t v) {
    return (v.size > 0u && v.ptr != nullptr && memchr(v.ptr, 0, v.size) != nullptr);
}

typedef struct {
    proven_allocator_t  alloc;
    bool                use_tls;
    CredHandle          cred;
    bool                has_cred;
    CtxtHandle          sec_ctx;
    bool                has_ctx;
    ULONG               ctx_attrs;
    SecPkgContext_Sizes sizes;
    bool                have_sizes;
    rs_win_gss_phase_t  phase;
    uint8_t             chosen_layer;
    uint32_t            max_buf;
    uint32_t            ssf;
    wchar_t            *spn;
    uint8_t            *out_tok;
    size_t              out_tok_len;
} rs_win_gss_ctx_t;

static void rs_win_gss_clear_out_tok(rs_win_gss_ctx_t *ctx) {
    if (ctx != nullptr && ctx->out_tok != nullptr) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = ctx->out_tok, .size = ctx->out_tok_len });
        ctx->alloc.free_fn(ctx->alloc.ctx, ctx->out_tok);
        ctx->out_tok = nullptr;
        ctx->out_tok_len = 0u;
    }
}

static proven_err_t rs_win_utf8_to_wide_alloc(
    proven_allocator_t alloc,
    proven_u8str_view_t utf8,
    wchar_t **out_w,
    size_t *out_wchars) {
    if (out_w == nullptr || out_wchars == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_w = nullptr;
    *out_wchars = 0u;
    if (utf8.size == 0u || utf8.ptr == nullptr) {
        return PROVEN_OK;
    }
    if (utf8.size > 4096u) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)utf8.ptr, (int)utf8.size, nullptr, 0);
    if (needed <= 0) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    size_t bytes = 0u;
    if (PROVEN_CKD_MUL(&bytes, (size_t)needed + 1u, sizeof(wchar_t))) {
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, bytes, sizeof(wchar_t));
    if (!proven_is_ok(mem.err)) {
        return mem.err;
    }
    wchar_t *wbuf = (wchar_t *)mem.value.ptr;
    int converted = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)utf8.ptr, (int)utf8.size, wbuf, needed);
    if (converted != needed) {
        SecureZeroMemory(wbuf, bytes);
        alloc.free_fn(alloc.ctx, wbuf);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    wbuf[needed] = L'\0';
    *out_w = wbuf;
    *out_wchars = (size_t)needed;
    return PROVEN_OK;
}

static proven_err_t rs_win_gss_copy_sspi_out(
    rs_win_gss_ctx_t *ctx,
    const SecBuffer *sbuf,
    bool *out_has_tok,
    proven_mem_view_t *out_tok) {
    rs_win_gss_clear_out_tok(ctx);
    *out_has_tok = false;
    *out_tok = (proven_mem_view_t){ 0 };
    if (sbuf == nullptr || sbuf->pvBuffer == nullptr || sbuf->cbBuffer == 0u) {
        return PROVEN_OK;
    }
    if (sbuf->cbBuffer > RS_SASL_MAX_DATA_LEN) {
        (void)g_sspi.ft->FreeContextBuffer(sbuf->pvBuffer);
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t m = ctx->alloc.alloc_fn(ctx->alloc.ctx, sbuf->cbBuffer, 1u);
    if (!proven_is_ok(m.err)) {
        (void)g_sspi.ft->FreeContextBuffer(sbuf->pvBuffer);
        return m.err;
    }
    memcpy(m.value.ptr, sbuf->pvBuffer, sbuf->cbBuffer);
    (void)g_sspi.ft->FreeContextBuffer(sbuf->pvBuffer);
    ctx->out_tok = m.value.ptr;
    ctx->out_tok_len = sbuf->cbBuffer;
    *out_has_tok = true;
    out_tok->ptr = ctx->out_tok;
    out_tok->size = ctx->out_tok_len;
    return PROVEN_OK;
}

static proven_err_t rs_win_gss_encode_msg(
    rs_win_gss_ctx_t *ctx,
    ULONG qop,
    proven_mem_view_t plaintext,
    uint8_t **out_ptr,
    size_t *out_size) {
    *out_ptr = nullptr;
    *out_size = 0u;
    if (!ctx->have_sizes) {
        SECURITY_STATUS qst = g_sspi.ft->QueryContextAttributesW(
            &ctx->sec_ctx, SECPKG_ATTR_SIZES, &ctx->sizes);
        if (qst != SEC_E_OK) {
            return PROVEN_ERR_INVALID_STATE;
        }
        ctx->have_sizes = true;
    }
    if (plaintext.size > RS_SASL_MAX_SSF_FRAME || (plaintext.size > 0u && plaintext.ptr == nullptr)) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    size_t total = 0u;
    if (PROVEN_CKD_ADD(&total, (size_t)ctx->sizes.cbSecurityTrailer, plaintext.size) ||
        PROVEN_CKD_ADD(&total, total, (size_t)ctx->sizes.cbBlockSize) ||
        total == 0u) {
        return PROVEN_ERR_OVERFLOW;
    }

    proven_result_mem_mut_t mem = ctx->alloc.alloc_fn(ctx->alloc.ctx, total, 16u);
    if (!proven_is_ok(mem.err)) {
        return mem.err;
    }
    uint8_t *buf = mem.value.ptr;
    uint8_t *tok_p = buf;
    uint8_t *data_p = buf + ctx->sizes.cbSecurityTrailer;
    uint8_t *pad_p = data_p + plaintext.size;
    if (plaintext.size > 0u) {
        memcpy(data_p, plaintext.ptr, plaintext.size);
    }

    SecBuffer sbufs[3] = {
        { .cbBuffer = ctx->sizes.cbSecurityTrailer, .BufferType = SECBUFFER_TOKEN,   .pvBuffer = tok_p },
        { .cbBuffer = (unsigned long)plaintext.size, .BufferType = SECBUFFER_DATA,    .pvBuffer = data_p },
        { .cbBuffer = ctx->sizes.cbBlockSize,       .BufferType = SECBUFFER_PADDING, .pvBuffer = pad_p },
    };
    SecBufferDesc desc = {
        .ulVersion = SECBUFFER_VERSION,
        .cBuffers = 3u,
        .pBuffers = sbufs,
    };

    SECURITY_STATUS st = g_sspi.ft->EncryptMessage(&ctx->sec_ctx, qop, &desc, 0u);
    if (st != SEC_E_OK) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = buf, .size = total });
        ctx->alloc.free_fn(ctx->alloc.ctx, buf);
        return PROVEN_ERR_PROTOCOL;
    }

    size_t packed = 0u;
    if (sbufs[0].cbBuffer > 0u) {
        packed = sbufs[0].cbBuffer;
    }
    if (sbufs[1].cbBuffer > 0u) {
        if (sbufs[1].pvBuffer != buf + packed) {
            memmove(buf + packed, sbufs[1].pvBuffer, sbufs[1].cbBuffer);
        }
        packed += sbufs[1].cbBuffer;
    }
    if (sbufs[2].cbBuffer > 0u) {
        if (sbufs[2].pvBuffer != buf + packed) {
            memmove(buf + packed, sbufs[2].pvBuffer, sbufs[2].cbBuffer);
        }
        packed += sbufs[2].cbBuffer;
    }

    if (packed < total) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = buf + packed, .size = total - packed });
    }
    *out_ptr = buf;
    *out_size = packed;
    return PROVEN_OK;
}

static proven_err_t rs_win_gss_start(
    void *vctx,
    proven_u8str_view_t mechlist,
    char *out_mech,
    size_t mech_cap,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    (void)mechlist;
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || out_mech == nullptr || mech_cap < 7u ||
        out_has_token == nullptr || out_token == nullptr || out_complete == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    snprintf(out_mech, mech_cap, "GSSAPI");
    out_mech[mech_cap - 1u] = '\0';

    ULONG req = ISC_REQ_MUTUAL_AUTH | ISC_REQ_INTEGRITY | ISC_REQ_CONFIDENTIALITY |
                ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT | ISC_REQ_ALLOCATE_MEMORY;
    SecBuffer out_sbuf = { .cbBuffer = 0u, .BufferType = SECBUFFER_TOKEN, .pvBuffer = nullptr };
    SecBufferDesc out_desc = { .ulVersion = SECBUFFER_VERSION, .cBuffers = 1u, .pBuffers = &out_sbuf };
    TimeStamp expiry = { 0 };

    SECURITY_STATUS st = g_sspi.ft->InitializeSecurityContextW(
        &ctx->cred,
        nullptr,
        ctx->spn,
        req,
        0u,
        SECURITY_NETWORK_DREP,
        nullptr,
        0u,
        &ctx->sec_ctx,
        &out_desc,
        &ctx->ctx_attrs,
        &expiry);
    if (st != SEC_E_OK &&
        st != SEC_I_CONTINUE_NEEDED &&
        st != SEC_I_COMPLETE_NEEDED &&
        st != SEC_I_COMPLETE_AND_CONTINUE) {
        if (out_sbuf.pvBuffer != nullptr) {
            (void)g_sspi.ft->FreeContextBuffer(out_sbuf.pvBuffer);
        }
        return PROVEN_ERR_PERMISSION;
    }
    ctx->has_ctx = true;

    if ((st == SEC_I_COMPLETE_NEEDED || st == SEC_I_COMPLETE_AND_CONTINUE) &&
        g_sspi.ft->CompleteAuthToken != nullptr) {
        SECURITY_STATUS cst = g_sspi.ft->CompleteAuthToken(&ctx->sec_ctx, &out_desc);
        if (cst != SEC_E_OK) {
            if (out_sbuf.pvBuffer != nullptr) {
                (void)g_sspi.ft->FreeContextBuffer(out_sbuf.pvBuffer);
            }
            return PROVEN_ERR_PERMISSION;
        }
    }

    proven_err_t err = rs_win_gss_copy_sspi_out(ctx, &out_sbuf, out_has_token, out_token);
    if (!proven_is_ok(err)) {
        return err;
    }

    if (st == SEC_E_OK || st == SEC_I_COMPLETE_NEEDED) {
        if ((ctx->ctx_attrs & k_win_gss_req_ret_attrs) != k_win_gss_req_ret_attrs) {
            rs_win_gss_clear_out_tok(ctx);
            *out_has_token = false;
            *out_token = (proven_mem_view_t){ 0 };
            return PROVEN_ERR_PROTOCOL;
        }
        ctx->phase = RS_WIN_GSS_PHASE_SEC_LAYER;
    } else {
        ctx->phase = RS_WIN_GSS_PHASE_AUTH;
    }
    *out_complete = false;
    return PROVEN_OK;
}

static proven_err_t rs_win_gss_step(
    void *vctx,
    bool has_serverin,
    proven_mem_view_t serverin,
    bool *out_has_token,
    proven_mem_view_t *out_token,
    bool *out_complete) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || out_has_token == nullptr || out_token == nullptr || out_complete == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    rs_win_gss_clear_out_tok(ctx);
    *out_has_token = false;
    *out_token = (proven_mem_view_t){ 0 };

    if (ctx->phase == RS_WIN_GSS_PHASE_AUTH) {
        if (!has_serverin || serverin.ptr == nullptr || serverin.size == 0u ||
            serverin.size > RS_SASL_MAX_DATA_LEN) {
            return PROVEN_ERR_PROTOCOL;
        }
        ULONG req = ISC_REQ_MUTUAL_AUTH | ISC_REQ_INTEGRITY | ISC_REQ_CONFIDENTIALITY |
                    ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT | ISC_REQ_ALLOCATE_MEMORY;
        SecBuffer in_sbuf = {
            .cbBuffer = (unsigned long)serverin.size,
            .BufferType = SECBUFFER_TOKEN,
            .pvBuffer = (void *)(uintptr_t)serverin.ptr,
        };
        SecBufferDesc in_desc = { .ulVersion = SECBUFFER_VERSION, .cBuffers = 1u, .pBuffers = &in_sbuf };
        SecBuffer out_sbuf = { .cbBuffer = 0u, .BufferType = SECBUFFER_TOKEN, .pvBuffer = nullptr };
        SecBufferDesc out_desc = { .ulVersion = SECBUFFER_VERSION, .cBuffers = 1u, .pBuffers = &out_sbuf };
        TimeStamp expiry = { 0 };

        SECURITY_STATUS st = g_sspi.ft->InitializeSecurityContextW(
            &ctx->cred,
            &ctx->sec_ctx,
            ctx->spn,
            req,
            0u,
            SECURITY_NETWORK_DREP,
            &in_desc,
            0u,
            &ctx->sec_ctx,
            &out_desc,
            &ctx->ctx_attrs,
            &expiry);
        if (st != SEC_E_OK &&
            st != SEC_I_CONTINUE_NEEDED &&
            st != SEC_I_COMPLETE_NEEDED &&
            st != SEC_I_COMPLETE_AND_CONTINUE) {
            if (out_sbuf.pvBuffer != nullptr) {
                (void)g_sspi.ft->FreeContextBuffer(out_sbuf.pvBuffer);
            }
            return PROVEN_ERR_PERMISSION;
        }
        if ((st == SEC_I_COMPLETE_NEEDED || st == SEC_I_COMPLETE_AND_CONTINUE) &&
            g_sspi.ft->CompleteAuthToken != nullptr) {
            SECURITY_STATUS cst = g_sspi.ft->CompleteAuthToken(&ctx->sec_ctx, &out_desc);
            if (cst != SEC_E_OK) {
                if (out_sbuf.pvBuffer != nullptr) {
                    (void)g_sspi.ft->FreeContextBuffer(out_sbuf.pvBuffer);
                }
                return PROVEN_ERR_PERMISSION;
            }
        }

        proven_err_t err = rs_win_gss_copy_sspi_out(ctx, &out_sbuf, out_has_token, out_token);
        if (!proven_is_ok(err)) {
            return err;
        }
        if (st == SEC_E_OK || st == SEC_I_COMPLETE_NEEDED) {
            if ((ctx->ctx_attrs & k_win_gss_req_ret_attrs) != k_win_gss_req_ret_attrs) {
                rs_win_gss_clear_out_tok(ctx);
                *out_has_token = false;
                *out_token = (proven_mem_view_t){ 0 };
                return PROVEN_ERR_PROTOCOL;
            }
            ctx->phase = RS_WIN_GSS_PHASE_SEC_LAYER;
            if (!*out_has_token) {
                /* RFC 4752 step 3 requires an explicit empty client token when server keeps stepping. */
                *out_has_token = true;
                *out_token = (proven_mem_view_t){ .ptr = nullptr, .size = 0u };
            }
        }
        *out_complete = false;
        return PROVEN_OK;
    }

    if (ctx->phase == RS_WIN_GSS_PHASE_SEC_LAYER) {
        if (!has_serverin || serverin.ptr == nullptr || serverin.size == 0u ||
            serverin.size > RS_SASL_MAX_DATA_LEN) {
            return PROVEN_ERR_PROTOCOL;
        }
        proven_result_mem_mut_t in_mem = ctx->alloc.alloc_fn(ctx->alloc.ctx, serverin.size, 8u);
        if (!proven_is_ok(in_mem.err)) {
            return in_mem.err;
        }
        memcpy(in_mem.value.ptr, serverin.ptr, serverin.size);

        SecBuffer dbufs[2] = {
            { .cbBuffer = (unsigned long)serverin.size, .BufferType = SECBUFFER_STREAM, .pvBuffer = in_mem.value.ptr },
            { .cbBuffer = 0u,                          .BufferType = SECBUFFER_DATA,   .pvBuffer = nullptr },
        };
        SecBufferDesc ddesc = { .ulVersion = SECBUFFER_VERSION, .cBuffers = 2u, .pBuffers = dbufs };
        ULONG qop = 0u;
        SECURITY_STATUS st = g_sspi.ft->DecryptMessage(&ctx->sec_ctx, &ddesc, 0u, &qop);
        if (st != SEC_E_OK || dbufs[1].cbBuffer != 4u || dbufs[1].pvBuffer == nullptr) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = in_mem.value.ptr, .size = serverin.size });
            ctx->alloc.free_fn(ctx->alloc.ctx, in_mem.value.ptr);
            return PROVEN_ERR_PROTOCOL;
        }

        const uint8_t *pt = (const uint8_t *)dbufs[1].pvBuffer;
        uint8_t srv_layers = pt[0];
        uint32_t srv_maxbuf = ((uint32_t)pt[1] << 16) | ((uint32_t)pt[2] << 8) | (uint32_t)pt[3];
        proven_mem_wipe((proven_mem_mut_t){ .ptr = in_mem.value.ptr, .size = serverin.size });
        ctx->alloc.free_fn(ctx->alloc.ctx, in_mem.value.ptr);

        uint8_t chosen_layer = 0u;
        uint32_t chosen_maxbuf = 0u;
        uint32_t ssf = 0u;
        proven_err_t err = rs_sasl_rfc4752_select_layer(
            srv_layers, srv_maxbuf, ctx->use_tls, &chosen_layer, &chosen_maxbuf, &ssf);
        if (!proven_is_ok(err)) {
            return err;
        }
        if (chosen_layer == RS_SASL_GSS_LAYER_CONF &&
            (ctx->ctx_attrs & ISC_RET_CONFIDENTIALITY) == 0u) {
            return PROVEN_ERR_PROTOCOL;
        }
        if (chosen_layer != RS_SASL_GSS_LAYER_NONE) {
            if (!ctx->have_sizes) {
                SECURITY_STATUS qst = g_sspi.ft->QueryContextAttributesW(
                    &ctx->sec_ctx, SECPKG_ATTR_SIZES, &ctx->sizes);
                if (qst != SEC_E_OK) {
                    return PROVEN_ERR_INVALID_STATE;
                }
                ctx->have_sizes = true;
            }
            size_t overhead = 0u;
            if (PROVEN_CKD_ADD(&overhead,
                               (size_t)ctx->sizes.cbSecurityTrailer,
                               (size_t)ctx->sizes.cbBlockSize) ||
                overhead >= (size_t)chosen_maxbuf) {
                return PROVEN_ERR_PROTOCOL;
            }
        }

        uint8_t rep[4] = {
            chosen_layer,
            (uint8_t)((chosen_maxbuf >> 16) & 0xffu),
            (uint8_t)((chosen_maxbuf >> 8) & 0xffu),
            (uint8_t)(chosen_maxbuf & 0xffu),
        };
        uint8_t *enc_ptr = nullptr;
        size_t enc_len = 0u;
        err = rs_win_gss_encode_msg(
            ctx, SECQOP_WRAP_NO_ENCRYPT,
            (proven_mem_view_t){ .ptr = rep, .size = sizeof(rep) },
            &enc_ptr, &enc_len);
        if (!proven_is_ok(err)) {
            return err;
        }

        ctx->out_tok = enc_ptr;
        ctx->out_tok_len = enc_len;
        ctx->chosen_layer = chosen_layer;
        ctx->max_buf = chosen_maxbuf;
        ctx->ssf = ssf;
        ctx->phase = RS_WIN_GSS_PHASE_DONE;
        *out_has_token = true;
        out_token->ptr = ctx->out_tok;
        out_token->size = ctx->out_tok_len;
        *out_complete = true;
        return PROVEN_OK;
    }

    return PROVEN_ERR_PROTOCOL;
}

static uint32_t rs_win_gss_get_ssf(void *vctx) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    return (ctx != nullptr) ? ctx->ssf : 0u;
}

static uint32_t rs_win_gss_get_max_buf(void *vctx) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || ctx->chosen_layer == RS_SASL_GSS_LAYER_NONE || ctx->max_buf == 0u) {
        return 0u;
    }
    if (!ctx->have_sizes) {
        SECURITY_STATUS qst = g_sspi.ft->QueryContextAttributesW(
            &ctx->sec_ctx, SECPKG_ATTR_SIZES, &ctx->sizes);
        if (qst != SEC_E_OK) {
            return 0u;
        }
        ctx->have_sizes = true;
    }
    size_t overhead = 0u;
    if (PROVEN_CKD_ADD(&overhead,
                       (size_t)ctx->sizes.cbSecurityTrailer,
                       (size_t)ctx->sizes.cbBlockSize) ||
        overhead >= (size_t)ctx->max_buf) {
        return 0u;
    }
    return (uint32_t)((size_t)ctx->max_buf - overhead);
}

static proven_err_t rs_win_gss_encode(
    void *vctx,
    proven_mem_view_t plaintext,
    proven_mem_view_t *out_wrapped) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || out_wrapped == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_wrapped = (proven_mem_view_t){ 0 };

    ULONG qop = (ctx->chosen_layer == RS_SASL_GSS_LAYER_CONF) ? 0u : SECQOP_WRAP_NO_ENCRYPT;
    uint8_t *enc = nullptr;
    size_t enc_len = 0u;
    proven_err_t err = rs_win_gss_encode_msg(ctx, qop, plaintext, &enc, &enc_len);
    if (!proven_is_ok(err)) return err;
    out_wrapped->ptr = enc;
    out_wrapped->size = enc_len;
    return PROVEN_OK;
}

static proven_err_t rs_win_gss_decode(
    void *vctx,
    proven_mem_view_t wrapped,
    proven_mem_view_t *out_plaintext) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || out_plaintext == nullptr || wrapped.size == 0u || wrapped.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_plaintext = (proven_mem_view_t){ 0 };
    if (wrapped.size > RS_SASL_MAX_SSF_FRAME) {
        return PROVEN_ERR_OVERFLOW;
    }

    proven_result_mem_mut_t mem = ctx->alloc.alloc_fn(ctx->alloc.ctx, wrapped.size, 16u);
    if (!proven_is_ok(mem.err)) {
        return mem.err;
    }
    memcpy(mem.value.ptr, wrapped.ptr, wrapped.size);

    SecBuffer dbufs[2] = {
        { .cbBuffer = (unsigned long)wrapped.size, .BufferType = SECBUFFER_STREAM, .pvBuffer = mem.value.ptr },
        { .cbBuffer = 0u,                          .BufferType = SECBUFFER_DATA,   .pvBuffer = nullptr },
    };
    SecBufferDesc ddesc = { .ulVersion = SECBUFFER_VERSION, .cBuffers = 2u, .pBuffers = dbufs };
    ULONG qop = 0u;
    SECURITY_STATUS st = g_sspi.ft->DecryptMessage(&ctx->sec_ctx, &ddesc, 0u, &qop);
    if (st != SEC_E_OK) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = mem.value.ptr, .size = wrapped.size });
        ctx->alloc.free_fn(ctx->alloc.ctx, mem.value.ptr);
        return PROVEN_ERR_PROTOCOL;
    }
    if (ctx->chosen_layer == RS_SASL_GSS_LAYER_CONF && qop == SECQOP_WRAP_NO_ENCRYPT) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = mem.value.ptr, .size = wrapped.size });
        ctx->alloc.free_fn(ctx->alloc.ctx, mem.value.ptr);
        return PROVEN_ERR_PROTOCOL;
    }

    size_t pt_len = dbufs[1].cbBuffer;
    if (pt_len > wrapped.size || (pt_len > 0u && dbufs[1].pvBuffer == nullptr)) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = mem.value.ptr, .size = wrapped.size });
        ctx->alloc.free_fn(ctx->alloc.ctx, mem.value.ptr);
        return PROVEN_ERR_PROTOCOL;
    }
    if (pt_len > 0u && dbufs[1].pvBuffer != mem.value.ptr) {
        memmove(mem.value.ptr, dbufs[1].pvBuffer, pt_len);
    }
    if (pt_len < wrapped.size) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = mem.value.ptr + pt_len, .size = wrapped.size - pt_len });
    }
    out_plaintext->ptr = mem.value.ptr;
    out_plaintext->size = pt_len;
    return PROVEN_OK;
}

static void rs_win_gss_free_buf(void *vctx, const uint8_t *ptr, size_t size) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr || ptr == nullptr) return;
    if (ptr == ctx->out_tok) {
        rs_win_gss_clear_out_tok(ctx);
        return;
    }
    if (size > 0u) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (uint8_t *)(uintptr_t)ptr, .size = size });
    }
    ctx->alloc.free_fn(ctx->alloc.ctx, (void *)(uintptr_t)ptr);
}

static void rs_win_gss_destroy(void *vctx) {
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)vctx;
    if (ctx == nullptr) return;
    proven_allocator_t alloc = ctx->alloc;
    rs_win_gss_clear_out_tok(ctx);
    if (ctx->has_ctx) {
        (void)g_sspi.ft->DeleteSecurityContext(&ctx->sec_ctx);
        ctx->has_ctx = false;
    }
    if (ctx->has_cred) {
        (void)g_sspi.ft->FreeCredentialsHandle(&ctx->cred);
        ctx->has_cred = false;
    }
    if (ctx->spn != nullptr) {
        alloc.free_fn(alloc.ctx, ctx->spn);
        ctx->spn = nullptr;
    }
    alloc.free_fn(alloc.ctx, ctx);
}

static proven_err_t rs_win_gss_create(
    const rs_sasl_params_t *params,
    rs_sasl_client_t *out_client) {
    if (params->host.size == 0u || params->host.ptr == nullptr ||
        (params->service.size > 0u && params->service.ptr == nullptr) ||
        (params->username.size > 0u && params->username.ptr == nullptr) ||
        (params->password.size > 0u && params->password.ptr == nullptr)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (rs_win_view_has_nul(params->host) ||
        rs_win_view_has_nul(params->service) ||
        rs_win_view_has_nul(params->username) ||
        rs_win_view_has_nul(params->password)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (params->service.size > 0u &&
        (memchr(params->service.ptr, '/', params->service.size) != nullptr ||
         memchr(params->service.ptr, '\\', params->service.size) != nullptr)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    proven_allocator_t alloc = params->alloc;
    proven_result_mem_mut_t cmem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_gss_ctx_t), 16u);
    if (!proven_is_ok(cmem.err)) return cmem.err;
    rs_win_gss_ctx_t *ctx = (rs_win_gss_ctx_t *)cmem.value.ptr;
    memset(ctx, 0, sizeof(*ctx));
    ctx->alloc = alloc;
    ctx->use_tls = params->use_tls;

    wchar_t *whost = nullptr;
    size_t whost_len = 0u;
    proven_err_t err = rs_win_utf8_to_wide_alloc(alloc, params->host, &whost, &whost_len);
    if (!proven_is_ok(err) || whost == nullptr) {
        alloc.free_fn(alloc.ctx, ctx);
        return proven_is_ok(err) ? PROVEN_ERR_INVALID_ARG : err;
    }

    wchar_t *wsvc = nullptr;
    size_t wsvc_len = 0u;
    const wchar_t *svc_ptr = L"spice";
    if (params->service.size > 0u) {
        err = rs_win_utf8_to_wide_alloc(alloc, params->service, &wsvc, &wsvc_len);
        if (!proven_is_ok(err) || wsvc == nullptr) {
            alloc.free_fn(alloc.ctx, whost);
            alloc.free_fn(alloc.ctx, ctx);
            return proven_is_ok(err) ? PROVEN_ERR_INVALID_ARG : err;
        }
        svc_ptr = wsvc;
    } else {
        wsvc_len = 5u;
    }

    size_t spn_chars = 0u;
    size_t spn_bytes = 0u;
    if (PROVEN_CKD_ADD(&spn_chars, wsvc_len, 1u) ||
        PROVEN_CKD_ADD(&spn_chars, spn_chars, whost_len) ||
        PROVEN_CKD_ADD(&spn_chars, spn_chars, 1u) ||
        PROVEN_CKD_MUL(&spn_bytes, spn_chars, sizeof(wchar_t))) {
        if (wsvc != nullptr) alloc.free_fn(alloc.ctx, wsvc);
        alloc.free_fn(alloc.ctx, whost);
        alloc.free_fn(alloc.ctx, ctx);
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t smem = alloc.alloc_fn(alloc.ctx, spn_bytes, sizeof(wchar_t));
    if (!proven_is_ok(smem.err)) {
        if (wsvc != nullptr) alloc.free_fn(alloc.ctx, wsvc);
        alloc.free_fn(alloc.ctx, whost);
        alloc.free_fn(alloc.ctx, ctx);
        return smem.err;
    }
    ctx->spn = (wchar_t *)smem.value.ptr;
    memcpy(ctx->spn, svc_ptr, wsvc_len * sizeof(wchar_t));
    ctx->spn[wsvc_len] = L'/';
    memcpy(ctx->spn + wsvc_len + 1u, whost, (whost_len + 1u) * sizeof(wchar_t));
    if (wsvc != nullptr) alloc.free_fn(alloc.ctx, wsvc);
    alloc.free_fn(alloc.ctx, whost);

    wchar_t *wuser = nullptr, *wdom = nullptr, *wpw = nullptr;
    size_t wuser_len = 0u, wdom_len = 0u, wpw_len = 0u;
    wchar_t empty_w[1] = { L'\0' };
    SEC_WINNT_AUTH_IDENTITY_W auth_id = { 0 };
    void *auth_ptr = nullptr;

    if (params->username.size > 0u) {
        wchar_t *wfull = nullptr;
        size_t wfull_len = 0u;
        err = rs_win_utf8_to_wide_alloc(alloc, params->username, &wfull, &wfull_len);
        if (!proven_is_ok(err)) {
            rs_win_gss_destroy(ctx);
            return err;
        }
        wchar_t *slash = wcschr(wfull, L'\\');
        if (slash != nullptr) {
            size_t dom_n = (size_t)(slash - wfull);
            size_t usr_n = wcslen(slash + 1u);
            wdom_len = dom_n;
            wuser_len = usr_n;
            proven_result_mem_mut_t dm = alloc.alloc_fn(alloc.ctx, (dom_n + 1u) * sizeof(wchar_t), sizeof(wchar_t));
            proven_result_mem_mut_t um = alloc.alloc_fn(alloc.ctx, (usr_n + 1u) * sizeof(wchar_t), sizeof(wchar_t));
            if (!proven_is_ok(dm.err) || !proven_is_ok(um.err)) {
                if (proven_is_ok(dm.err)) {
                    SecureZeroMemory(dm.value.ptr, (dom_n + 1u) * sizeof(wchar_t));
                    alloc.free_fn(alloc.ctx, dm.value.ptr);
                }
                if (proven_is_ok(um.err)) {
                    SecureZeroMemory(um.value.ptr, (usr_n + 1u) * sizeof(wchar_t));
                    alloc.free_fn(alloc.ctx, um.value.ptr);
                }
                SecureZeroMemory(wfull, (wfull_len + 1u) * sizeof(wchar_t));
                alloc.free_fn(alloc.ctx, wfull);
                rs_win_gss_destroy(ctx);
                return PROVEN_ERR_NOMEM;
            }
            wdom = (wchar_t *)dm.value.ptr;
            wuser = (wchar_t *)um.value.ptr;
            memcpy(wdom, wfull, dom_n * sizeof(wchar_t));
            wdom[dom_n] = L'\0';
            memcpy(wuser, slash + 1u, (usr_n + 1u) * sizeof(wchar_t));
            SecureZeroMemory(wfull, (wfull_len + 1u) * sizeof(wchar_t));
            alloc.free_fn(alloc.ctx, wfull);
        } else {
            wuser = wfull;
            wuser_len = wfull_len;
        }

        if (params->password.size > 0u) {
            err = rs_win_utf8_to_wide_alloc(alloc, params->password, &wpw, &wpw_len);
            if (!proven_is_ok(err)) {
                if (wdom != nullptr) {
                    SecureZeroMemory(wdom, (wdom_len + 1u) * sizeof(wchar_t));
                    alloc.free_fn(alloc.ctx, wdom);
                }
                if (wuser != nullptr) {
                    SecureZeroMemory(wuser, (wuser_len + 1u) * sizeof(wchar_t));
                    alloc.free_fn(alloc.ctx, wuser);
                }
                rs_win_gss_destroy(ctx);
                return err;
            }
        }

        auth_id.User = (unsigned short *)wuser;
        auth_id.UserLength = (unsigned long)wuser_len;
        auth_id.Domain = (unsigned short *)wdom;
        auth_id.DomainLength = (unsigned long)wdom_len;
        auth_id.Password = (unsigned short *)(wpw != nullptr ? wpw : empty_w);
        auth_id.PasswordLength = (unsigned long)wpw_len;
        auth_id.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
        auth_ptr = &auth_id;
    }

    TimeStamp expiry = { 0 };
    SECURITY_STATUS st = g_sspi.ft->AcquireCredentialsHandleW(
        nullptr,
        (SEC_WCHAR *)L"Kerberos",
        SECPKG_CRED_OUTBOUND,
        nullptr,
        auth_ptr,
        nullptr,
        nullptr,
        &ctx->cred,
        &expiry);

    if (wpw != nullptr) {
        SecureZeroMemory(wpw, (wpw_len + 1u) * sizeof(wchar_t));
        alloc.free_fn(alloc.ctx, wpw);
    }
    if (wuser != nullptr) {
        SecureZeroMemory(wuser, (wuser_len + 1u) * sizeof(wchar_t));
        alloc.free_fn(alloc.ctx, wuser);
    }
    if (wdom != nullptr) {
        SecureZeroMemory(wdom, (wdom_len + 1u) * sizeof(wchar_t));
        alloc.free_fn(alloc.ctx, wdom);
    }

    if (st != SEC_E_OK) {
        rs_win_gss_destroy(ctx);
        return PROVEN_ERR_PERMISSION;
    }
    ctx->has_cred = true;

    *out_client = (rs_sasl_client_t){
        .ctx = ctx,
        .start_fn = rs_win_gss_start,
        .step_fn = rs_win_gss_step,
        .get_ssf_fn = rs_win_gss_get_ssf,
        .get_max_buf_fn = rs_win_gss_get_max_buf,
        .encode_fn = rs_win_gss_encode,
        .decode_fn = rs_win_gss_decode,
        .free_buf_fn = rs_win_gss_free_buf,
        .destroy_fn = rs_win_gss_destroy,
    };
    return PROVEN_OK;
}

static proven_err_t rs_win_sasl_create(
    void *factory_ctx,
    const rs_sasl_params_t *params,
    proven_u8str_view_t mechlist,
    rs_sasl_client_t *out_client) {
    (void)factory_ctx;
    if (params == nullptr || out_client == nullptr || !proven_alloc_is_valid(params->alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    if (rs_sasl_mechlist_contains(mechlist, "GSSAPI") && rs_win_sasl_probe_kerberos()) {
        return rs_win_gss_create(params, out_client);
    }

    const rs_sasl_provider_t *plain = rs_sasl_plain_provider();
    if (plain != nullptr && plain->create_fn != nullptr) {
        return plain->create_fn(plain->factory_ctx, params, mechlist, out_client);
    }
    return PROVEN_ERR_UNSUPPORTED;
}

static const rs_sasl_provider_t k_win_sasl_provider = {
    .factory_ctx = nullptr,
    .create_fn = rs_win_sasl_create,
};

const rs_sasl_provider_t *rs_win_sasl_provider(void) {
    return &k_win_sasl_provider;
}

#endif /* _WIN32 */
