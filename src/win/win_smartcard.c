/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "win_smartcard.h"
#include "win_log.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef ULONG_PTR rs_scard_handle_t;
typedef ULONG_PTR rs_scard_context_t;

typedef struct {
    const char *szReader;
    void       *pvUserData;
    DWORD       dwCurrentState;
    DWORD       dwEventState;
    DWORD       cbAtr;
    BYTE        rgbAtr[36];
} rs_pcsc_readerstate_a_t;

typedef struct {
    DWORD dwProtocol;
    DWORD cbPciLength;
} rs_pcsc_io_request_t;

static constexpr LONG  RS_PCSC_S_SUCCESS     = 0;
static constexpr DWORD RS_PCSC_SCOPE_USER    = 0u;
static constexpr DWORD RS_PCSC_SHARE_SHARED  = 2u;
static constexpr DWORD RS_PCSC_PROTO_T0      = 1u;
static constexpr DWORD RS_PCSC_PROTO_T1      = 2u;
static constexpr DWORD RS_PCSC_LEAVE_CARD    = 0u;
static constexpr DWORD RS_PCSC_AUTOALLOCATE  = 0xFFFFFFFFu;
static constexpr DWORD RS_PCSC_STATE_UNAWARE = 0x0000u;
static constexpr DWORD RS_PCSC_STATE_PRESENT = 0x0020u;

typedef LONG (WINAPI *pfn_scard_establish_t)(DWORD, const void *, const void *, rs_scard_context_t *);
typedef LONG (WINAPI *pfn_scard_release_t)(rs_scard_context_t);
typedef LONG (WINAPI *pfn_scard_list_readers_a_t)(rs_scard_context_t, const char *, char *, DWORD *);
typedef LONG (WINAPI *pfn_scard_get_status_a_t)(rs_scard_context_t, DWORD, rs_pcsc_readerstate_a_t *, DWORD);
typedef LONG (WINAPI *pfn_scard_connect_a_t)(rs_scard_context_t, const char *, DWORD, DWORD, rs_scard_handle_t *, DWORD *);
typedef LONG (WINAPI *pfn_scard_disconnect_t)(rs_scard_handle_t, DWORD);
typedef LONG (WINAPI *pfn_scard_transmit_t)(
    rs_scard_handle_t,
    const rs_pcsc_io_request_t *,
    const BYTE *,
    DWORD,
    rs_pcsc_io_request_t *,
    BYTE *,
    DWORD *);
typedef LONG (WINAPI *pfn_scard_free_mem_t)(rs_scard_context_t, const void *);

struct rs_win_scard_ctx {
    HMODULE                     dll;
    rs_scard_context_t          hctx;
    bool                        has_hctx;
    rs_scard_state_t            core;
    rs_scard_handle_t           cards[RS_SCARD_MAX_READERS];
    bool                        card_open[RS_SCARD_MAX_READERS];
    DWORD                       protos[RS_SCARD_MAX_READERS];

    pfn_scard_establish_t       EstablishContext;
    pfn_scard_release_t         ReleaseContext;
    pfn_scard_list_readers_a_t  ListReadersA;
    pfn_scard_get_status_a_t    GetStatusChangeA;
    pfn_scard_connect_a_t       ConnectA;
    pfn_scard_disconnect_t      Disconnect;
    pfn_scard_transmit_t        Transmit;
    pfn_scard_free_mem_t        FreeMemory;
};

static FARPROC rs_load_sym(HMODULE dll, const char *name) {
    return GetProcAddress(dll, name);
}

static proven_err_t rs_scard_send_wire(rs_spice_channel_t *ch, const uint8_t *buf, size_t len) {
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_SMARTCARD_DATA,
        (proven_mem_view_t){ .ptr = buf, .size = len },
        proven_net_deadline_in(3000u));
}

static bool rs_scard_is_ctx_dead(LONG rc) {
    DWORD d = (DWORD)rc;
    return d == 0x8010001Du || /* SCARD_E_NO_SERVICE */
           d == 0x8010001Eu || /* SCARD_E_SERVICE_STOPPED */
           d == 0x80100003u;   /* SCARD_E_INVALID_HANDLE */
}

static void rs_close_slot_card(rs_win_scard_ctx_t *ctx, size_t slot) {
    if (ctx->card_open[slot]) {
        if (ctx->Disconnect != nullptr) {
            (void)ctx->Disconnect(ctx->cards[slot], RS_PCSC_LEAVE_CARD);
        }
        ctx->card_open[slot] = false;
        ctx->cards[slot] = 0u;
        ctx->protos[slot] = 0u;
    }
}

static void rs_scard_reset_context(rs_win_scard_ctx_t *ctx) {
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        rs_close_slot_card(ctx, i);
    }
    if (ctx->has_hctx && ctx->ReleaseContext != nullptr) {
        (void)ctx->ReleaseContext(ctx->hctx);
    }
    ctx->has_hctx = false;
    ctx->hctx = 0u;
}

static void rs_try_connect_card(rs_win_scard_ctx_t *ctx, size_t slot) {
    if (ctx->card_open[slot] || ctx->ConnectA == nullptr || !ctx->core.readers[slot].in_use) return;
    rs_scard_handle_t hc = 0u;
    DWORD proto = 0u;
    LONG rc = ctx->ConnectA(
        ctx->hctx, ctx->core.readers[slot].name,
        RS_PCSC_SHARE_SHARED, RS_PCSC_PROTO_T0 | RS_PCSC_PROTO_T1,
        &hc, &proto);
    if (rc == RS_PCSC_S_SUCCESS) {
        ctx->cards[slot] = hc;
        ctx->protos[slot] = proto;
        ctx->card_open[slot] = true;
    }
}

bool rs_win_scard_create(rs_win_scard_ctx_t **out_ctx) {
    if (out_ctx == nullptr) return false;
    *out_ctx = nullptr;

    HMODULE dll = LoadLibraryExW(L"winscard.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dll == nullptr) return false;

    rs_win_scard_ctx_t *ctx = (rs_win_scard_ctx_t *)calloc(1u, sizeof(*ctx));
    if (ctx == nullptr) {
        FreeLibrary(dll);
        return false;
    }
    ctx->dll = dll;
    rs_scard_state_init(&ctx->core);

    union { FARPROC fp; pfn_scard_establish_t fn; } f1 = { .fp = rs_load_sym(dll, "SCardEstablishContext") };
    union { FARPROC fp; pfn_scard_release_t fn; } f2 = { .fp = rs_load_sym(dll, "SCardReleaseContext") };
    union { FARPROC fp; pfn_scard_list_readers_a_t fn; } f3 = { .fp = rs_load_sym(dll, "SCardListReadersA") };
    union { FARPROC fp; pfn_scard_get_status_a_t fn; } f4 = { .fp = rs_load_sym(dll, "SCardGetStatusChangeA") };
    union { FARPROC fp; pfn_scard_connect_a_t fn; } f5 = { .fp = rs_load_sym(dll, "SCardConnectA") };
    union { FARPROC fp; pfn_scard_disconnect_t fn; } f6 = { .fp = rs_load_sym(dll, "SCardDisconnect") };
    union { FARPROC fp; pfn_scard_transmit_t fn; } f7 = { .fp = rs_load_sym(dll, "SCardTransmit") };
    union { FARPROC fp; pfn_scard_free_mem_t fn; } f8 = { .fp = rs_load_sym(dll, "SCardFreeMemory") };

    ctx->EstablishContext = f1.fn;
    ctx->ReleaseContext = f2.fn;
    ctx->ListReadersA = f3.fn;
    ctx->GetStatusChangeA = f4.fn;
    ctx->ConnectA = f5.fn;
    ctx->Disconnect = f6.fn;
    ctx->Transmit = f7.fn;
    ctx->FreeMemory = f8.fn;

    if (ctx->EstablishContext == nullptr || ctx->ReleaseContext == nullptr ||
        ctx->ListReadersA == nullptr || ctx->GetStatusChangeA == nullptr ||
        ctx->ConnectA == nullptr || ctx->Disconnect == nullptr ||
        ctx->Transmit == nullptr || ctx->FreeMemory == nullptr) {
        free(ctx);
        FreeLibrary(dll);
        return false;
    }

    if (ctx->EstablishContext(RS_PCSC_SCOPE_USER, nullptr, nullptr, &ctx->hctx) == RS_PCSC_S_SUCCESS) {
        ctx->has_hctx = true;
    }
    *out_ctx = ctx;
    return true;
}

void rs_win_scard_destroy(rs_win_scard_ctx_t *ctx) {
    if (ctx == nullptr) return;
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        rs_close_slot_card(ctx, i);
    }
    if (ctx->has_hctx && ctx->ReleaseContext != nullptr) {
        (void)ctx->ReleaseContext(ctx->hctx);
        ctx->has_hctx = false;
    }
    if (ctx->dll != nullptr) {
        FreeLibrary(ctx->dll);
        ctx->dll = nullptr;
    }
    free(ctx);
}

proven_err_t rs_win_scard_sync_readers(
    rs_win_scard_ctx_t *ctx,
    rs_spice_channel_t *ch,
    uint32_t *out_reader_count) {
    if (ctx == nullptr || ch == nullptr) return PROVEN_ERR_INVALID_ARG;

    if (!ctx->has_hctx) {
        if (ctx->EstablishContext(RS_PCSC_SCOPE_USER, nullptr, nullptr, &ctx->hctx) != RS_PCSC_S_SUCCESS) {
            if (out_reader_count != nullptr) *out_reader_count = 0u;
            return PROVEN_OK;
        }
        ctx->has_hctx = true;
    }

    char *multi_sz = nullptr;
    DWORD cch = RS_PCSC_AUTOALLOCATE;
    LONG rc = ctx->ListReadersA(ctx->hctx, nullptr, (char *)(void *)&multi_sz, &cch);
    if (rs_scard_is_ctx_dead(rc)) {
        if (multi_sz != nullptr) (void)ctx->FreeMemory(ctx->hctx, multi_sz);
        rs_scard_reset_context(ctx);
        if (out_reader_count != nullptr) *out_reader_count = 0u;
        return PROVEN_OK;
    }

    const char *present_names[RS_SCARD_MAX_READERS] = { 0 };
    size_t present_n = 0u;
    if (rc == RS_PCSC_S_SUCCESS && multi_sz != nullptr) {
        const char *p = multi_sz;
        while (*p != '\0' && present_n < RS_SCARD_MAX_READERS) {
            present_names[present_n++] = p;
            p += strlen(p) + 1u;
        }
    }

    proven_err_t tx_err = PROVEN_OK;

    /* 1. Remove readers that disappeared */
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS && proven_is_ok(tx_err); ++i) {
        if (!ctx->core.readers[i].in_use) continue;
        bool still_there = false;
        for (size_t j = 0u; j < present_n; ++j) {
            char norm[RS_SCARD_READER_CAP];
            snprintf(norm, sizeof(norm), "%s", present_names[j]);
            if (strcmp(ctx->core.readers[i].name, norm) == 0) {
                still_there = true;
                break;
            }
        }
        if (!still_there) {
            rs_close_slot_card(ctx, i);
            if (ctx->core.readers[i].bound) {
                uint8_t msg[RS_VSC_HDR_BYTES];
                size_t mlen = 0u;
                if (proven_is_ok(rs_vsc_encode_reader_remove(
                        ctx->core.readers[i].reader_id, msg, sizeof(msg), &mlen))) {
                    tx_err = rs_scard_send_wire(ch, msg, mlen);
                }
            }
            rs_scard_remove_slot(&ctx->core, i);
        }
    }

    /* 2. Add newly discovered readers */
    for (size_t j = 0u; j < present_n && proven_is_ok(tx_err); ++j) {
        if (rs_scard_find_by_name(&ctx->core, present_names[j]) < 0) {
            size_t slot = 0u;
            if (proven_is_ok(rs_scard_register_pending(&ctx->core, present_names[j], &slot))) {
                uint8_t msg[RS_VSC_HDR_BYTES + RS_SCARD_READER_CAP];
                size_t mlen = 0u;
                if (proven_is_ok(rs_vsc_encode_reader_add(present_names[j], msg, sizeof(msg), &mlen))) {
                    tx_err = rs_scard_send_wire(ch, msg, mlen);
                    if (proven_is_ok(tx_err)) {
                        rs_win_log_appendf_utf8("INFO", "[Smartcard] Reader added: %s", present_names[j]);
                    }
                }
            }
        }
    }

    if (multi_sz != nullptr) {
        (void)ctx->FreeMemory(ctx->hctx, multi_sz);
        multi_sz = nullptr;
    }
    if (!proven_is_ok(tx_err)) {
        return tx_err;
    }

    /* 3. Poll card ATR state on active slots */
    rs_pcsc_readerstate_a_t states[RS_SCARD_MAX_READERS];
    size_t state_slots[RS_SCARD_MAX_READERS];
    DWORD scnt = 0u;
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (!ctx->core.readers[i].in_use) continue;
        memset(&states[scnt], 0, sizeof(states[scnt]));
        states[scnt].szReader = ctx->core.readers[i].name;
        states[scnt].dwCurrentState = RS_PCSC_STATE_UNAWARE;
        state_slots[scnt] = i;
        ++scnt;
    }

    if (scnt > 0u) {
        LONG gs_rc = ctx->GetStatusChangeA(ctx->hctx, 0u, states, scnt);
        if (rs_scard_is_ctx_dead(gs_rc)) {
            rs_scard_reset_context(ctx);
            if (out_reader_count != nullptr) *out_reader_count = 0u;
            return PROVEN_OK;
        }
        if (gs_rc == RS_PCSC_S_SUCCESS) {
            for (DWORD k = 0u; k < scnt && proven_is_ok(tx_err); ++k) {
                size_t slot = state_slots[k];
                bool now_present = ((states[k].dwEventState & RS_PCSC_STATE_PRESENT) != 0u);
                bool was_present = ctx->core.readers[slot].card_present;
                if (now_present && (!was_present || states[k].cbAtr != ctx->core.readers[slot].atr_len ||
                    (states[k].cbAtr > 0u && memcmp(states[k].rgbAtr, ctx->core.readers[slot].atr, states[k].cbAtr) != 0))) {
                    size_t alen = (states[k].cbAtr <= 36u) ? (size_t)states[k].cbAtr : 36u;
                    rs_scard_set_card(&ctx->core, slot, true, states[k].rgbAtr, alen);
                    rs_try_connect_card(ctx, slot);
                    if (ctx->core.readers[slot].bound && alen > 0u) {
                        uint8_t msg[RS_VSC_HDR_BYTES + RS_SCARD_ATR_MAX_BYTES];
                        size_t mlen = 0u;
                        if (proven_is_ok(rs_vsc_encode_atr(
                                ctx->core.readers[slot].reader_id,
                                (proven_mem_view_t){ .ptr = ctx->core.readers[slot].atr, .size = alen },
                                msg, sizeof(msg), &mlen))) {
                            tx_err = rs_scard_send_wire(ch, msg, mlen);
                        }
                    }
                } else if (!now_present && was_present) {
                    rs_close_slot_card(ctx, slot);
                    rs_scard_set_card(&ctx->core, slot, false, nullptr, 0u);
                    if (ctx->core.readers[slot].bound) {
                        uint8_t msg[RS_VSC_HDR_BYTES];
                        size_t mlen = 0u;
                        if (proven_is_ok(rs_vsc_encode_card_remove(
                                ctx->core.readers[slot].reader_id, msg, sizeof(msg), &mlen))) {
                            tx_err = rs_scard_send_wire(ch, msg, mlen);
                        }
                    }
                }
            }
        }
    }

    if (out_reader_count != nullptr) {
        uint32_t cnt = 0u;
        for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
            if (ctx->core.readers[i].in_use) ++cnt;
        }
        *out_reader_count = cnt;
    }
    return tx_err;
}

proven_err_t rs_win_scard_handle_msg(
    rs_win_scard_ctx_t *ctx,
    rs_spice_channel_t *ch,
    proven_mem_view_t body) {
    if (ctx == nullptr || ch == nullptr) return PROVEN_ERR_INVALID_ARG;
    uint32_t type = 0u, rid = 0u;
    proven_mem_view_t payload = { 0 };
    proven_err_t perr = rs_vsc_parse(body, &type, &rid, &payload);
    if (!proven_is_ok(perr)) return perr;

    switch (type) {
    case RS_VSC_INIT: {
        /* Echo VSC_INIT caps ack back if server sent Init */
        uint8_t stack_out[RS_VSC_HDR_BYTES + 256u];
        uint8_t *out = stack_out;
        size_t cap = sizeof(stack_out);
        if (payload.size > 256u) {
            cap = RS_VSC_HDR_BYTES + payload.size;
            out = (uint8_t *)malloc(cap);
            if (out == nullptr) return PROVEN_ERR_NOMEM;
        }
        size_t olen = 0u;
        proven_err_t werr = rs_vsc_encode(
            RS_VSC_INIT, RS_VSC_UNDEFINED_READER_ID, payload, out, cap, &olen);
        if (proven_is_ok(werr)) {
            werr = rs_scard_send_wire(ch, out, olen);
        }
        if (out != stack_out) free(out);
        return werr;
    }
    case RS_VSC_ERROR: {
        uint32_t code = (payload.size >= 4u) ? rs_get_u32_le(payload.ptr) : RS_VSC_ERR_GENERAL;
        size_t bound_slot = SIZE_MAX;
        if (proven_is_ok(rs_scard_on_vsc_error(&ctx->core, rid, code, &bound_slot))) {
            if (bound_slot < RS_SCARD_MAX_READERS &&
                ctx->core.readers[bound_slot].bound &&
                ctx->core.readers[bound_slot].card_present &&
                ctx->core.readers[bound_slot].atr_len > 0u) {
                uint8_t msg[RS_VSC_HDR_BYTES + RS_SCARD_ATR_MAX_BYTES];
                size_t mlen = 0u;
                if (proven_is_ok(rs_vsc_encode_atr(
                        rid,
                        (proven_mem_view_t){
                            .ptr = ctx->core.readers[bound_slot].atr,
                            .size = ctx->core.readers[bound_slot].atr_len
                        },
                        msg, sizeof(msg), &mlen))) {
                    return rs_scard_send_wire(ch, msg, mlen);
                }
            }
        }
        break;
    }
    case RS_VSC_APDU: {
        int slot = rs_scard_find_by_id(&ctx->core, rid);
        if (slot < 0) {
            uint8_t em[RS_VSC_HDR_BYTES + 4u];
            size_t el = 0u;
            if (proven_is_ok(rs_vsc_encode_error(rid, RS_VSC_ERR_GENERAL, em, sizeof(em), &el))) {
                return rs_scard_send_wire(ch, em, el);
            }
            return PROVEN_OK;
        }
        if (!ctx->card_open[slot]) rs_try_connect_card(ctx, (size_t)slot);
        if (!ctx->card_open[slot]) {
            uint8_t em[RS_VSC_HDR_BYTES + 4u];
            size_t el = 0u;
            if (proven_is_ok(rs_vsc_encode_error(rid, RS_VSC_ERR_GENERAL, em, sizeof(em), &el))) {
                return rs_scard_send_wire(ch, em, el);
            }
            return PROVEN_OK;
        }
        uint8_t *rsp_buf = (uint8_t *)malloc(RS_VSC_HDR_BYTES + RS_VSC_MAX_PAYLOAD);
        if (rsp_buf == nullptr) return PROVEN_ERR_NOMEM;
        rs_pcsc_io_request_t pci = {
            .dwProtocol = (ctx->protos[slot] == RS_PCSC_PROTO_T1) ? RS_PCSC_PROTO_T1 : RS_PCSC_PROTO_T0,
            .cbPciLength = (DWORD)sizeof(rs_pcsc_io_request_t),
        };
        DWORD rlen = RS_VSC_MAX_PAYLOAD;
        LONG rc = ctx->Transmit(
            ctx->cards[slot], &pci,
            payload.ptr, (DWORD)payload.size,
            nullptr, rsp_buf + RS_VSC_HDR_BYTES, &rlen);
        if ((DWORD)rc == 0x80100068u) { /* SCARD_W_RESET_CARD */
            rs_close_slot_card(ctx, (size_t)slot);
            rs_try_connect_card(ctx, (size_t)slot);
            if (ctx->card_open[slot]) {
                pci.dwProtocol = (ctx->protos[slot] == RS_PCSC_PROTO_T1)
                    ? RS_PCSC_PROTO_T1 : RS_PCSC_PROTO_T0;
                rlen = RS_VSC_MAX_PAYLOAD;
                rc = ctx->Transmit(
                    ctx->cards[slot], &pci,
                    payload.ptr, (DWORD)payload.size,
                    nullptr, rsp_buf + RS_VSC_HDR_BYTES, &rlen);
            }
        }
        if ((DWORD)rc == 0x80100069u) { /* SCARD_W_REMOVED_CARD */
            rs_close_slot_card(ctx, (size_t)slot);
        } else if (rs_scard_is_ctx_dead(rc)) {
            rs_scard_reset_context(ctx);
        }
        proven_err_t werr = PROVEN_OK;
        if (rc == RS_PCSC_S_SUCCESS) {
            size_t mlen = 0u;
            werr = rs_vsc_encode_apdu(
                rid, (proven_mem_view_t){ .ptr = rsp_buf + RS_VSC_HDR_BYTES, .size = (size_t)rlen },
                rsp_buf, RS_VSC_HDR_BYTES + RS_VSC_MAX_PAYLOAD, &mlen);
            if (proven_is_ok(werr)) werr = rs_scard_send_wire(ch, rsp_buf, mlen);
        } else {
            size_t el = 0u;
            if (proven_is_ok(rs_vsc_encode_error(rid, RS_VSC_ERR_GENERAL, rsp_buf, 64u, &el))) {
                werr = rs_scard_send_wire(ch, rsp_buf, el);
            }
        }
        free(rsp_buf);
        return werr;
    }
    case RS_VSC_FLUSH: {
        uint8_t fl[RS_VSC_HDR_BYTES];
        size_t flen = 0u;
        if (proven_is_ok(rs_vsc_encode(
                RS_VSC_FLUSH_COMPLETE, rid,
                (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
                fl, sizeof(fl), &flen))) {
            return rs_scard_send_wire(ch, fl, flen);
        }
        break;
    }
    case RS_VSC_READER_REMOVE:
    case RS_VSC_CARD_REMOVE: {
        int slot = rs_scard_find_by_id(&ctx->core, rid);
        if (slot >= 0) {
            rs_close_slot_card(ctx, (size_t)slot);
            if (type == RS_VSC_READER_REMOVE) rs_scard_remove_slot(&ctx->core, (size_t)slot);
            else rs_scard_set_card(&ctx->core, (size_t)slot, false, nullptr, 0u);
        }
        break;
    }
    default:
        break;
    }
    return PROVEN_OK;
}

#endif /* _WIN32 */
