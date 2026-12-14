/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_codec.h"
#include "win_log.h"

#include "proven/error.h"
#include "rs_wire.h"

#include <objbase.h>
#include <stdio.h>
#include <string.h>

void rs_sess_post_ui(rs_win_session_t *s, UINT msg, WPARAM wp, LPARAM lp) {
    if (s == nullptr || InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) return;
    EnterCriticalSection(&s->state_lock);
    HWND hwnd = s->notify_hwnd;
    LeaveCriticalSection(&s->state_lock);
    if (hwnd != nullptr && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)PostMessageW(hwnd, msg, wp, lp);
    }
}

void rs_sess_set_status(
    rs_win_session_t *s,
    rs_win_session_phase_t phase,
    const wchar_t *msg) {
    EnterCriticalSection(&s->state_lock);
    s->phase = phase;
    if (msg != nullptr) {
        wcsncpy(s->status_msg, msg, 383u);
        s->status_msg[383] = L'\0';
    }
    HWND hwnd = s->notify_hwnd;
    LeaveCriticalSection(&s->state_lock);
    if (hwnd != nullptr && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)PostMessageW(hwnd, WM_APP_SESSION_STATE, (WPARAM)phase, 0);
    }
}

void rs_sess_set_utf8_status(
    rs_win_session_t *s,
    rs_win_session_phase_t phase,
    const char *utf8_msg) {
    wchar_t wbuf[384] = { 0 };
    if (utf8_msg != nullptr && utf8_msg[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, utf8_msg, -1, wbuf, 384);
        wbuf[383] = L'\0';
    }
    rs_sess_set_status(s, phase, wbuf);
}

static bool rs_load_ca_file(
    proven_allocator_t alloc,
    const char *ca_path,
    proven_mem_t *out_pem,
    DWORD *out_win_err) {
    *out_pem = (proven_mem_t){ 0 };
    if (out_win_err != nullptr) *out_win_err = 0u;
    if (ca_path == nullptr || ca_path[0] == '\0') return true;

    wchar_t wpath[RS_PROFILE_CA_CAP];
    int n = MultiByteToWideChar(CP_UTF8, 0, ca_path, -1, wpath, (int)RS_PROFILE_CA_CAP);
    if (n <= 0) {
        if (out_win_err != nullptr) *out_win_err = GetLastError();
        return false;
    }

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (out_win_err != nullptr) *out_win_err = GetLastError();
        return false;
    }
    if (GetFileType(hf) != FILE_TYPE_DISK) {
        if (out_win_err != nullptr) *out_win_err = ERROR_INVALID_HANDLE;
        CloseHandle(hf);
        return false;
    }

    LARGE_INTEGER fsz = { 0 };
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > (LONGLONG)RS_WIN_CA_MAX_BYTES) {
        if (out_win_err != nullptr) *out_win_err = ERROR_INVALID_DATA;
        CloseHandle(hf);
        return false;
    }

    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, (size_t)fsz.QuadPart, 1u);
    if (!proven_is_ok(mem.err)) {
        if (out_win_err != nullptr) *out_win_err = ERROR_OUTOFMEMORY;
        CloseHandle(hf);
        return false;
    }

    DWORD total_target = (DWORD)fsz.QuadPart;
    DWORD total_read = 0u;
    DWORD rd_err = 0u;
    bool ok = true;
    while (total_read < total_target) {
        DWORD got = 0u;
        if (!ReadFile(hf, mem.value.ptr + total_read, total_target - total_read, &got, nullptr)) {
            rd_err = GetLastError();
            ok = false;
            break;
        }
        if (got == 0u) {
            rd_err = ERROR_HANDLE_EOF;
            ok = false;
            break;
        }
        total_read += got;
    }
    CloseHandle(hf);
    if (!ok || total_read != total_target) {
        if (out_win_err != nullptr) *out_win_err = rd_err;
        alloc.free_fn(alloc.ctx, mem.value.ptr);
        return false;
    }
    *out_pem = (proven_mem_t){ .ptr = mem.value.ptr, .size = mem.value.size };
    return true;
}

typedef struct {
    rs_win_session_t *s;
    rs_inputs_state_t *ist;
    bool              in_list;
    uint16_t          last_msg_type;
} rs_win_ch_ctx_t;

static proven_err_t rs_cur_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);
static proven_err_t rs_inp_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);
static proven_err_t rs_main_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);

typedef struct {
    rs_win_session_t          *s;
    rs_win_audio_out_t         out;
    rs_audio_playback_state_t  st;
    bool                       in_list;
} rs_pb_ctx_t;

typedef struct {
    rs_win_session_t         *s;
    rs_win_audio_in_t         in;
    rs_audio_record_state_t   st;
    bool                      opus_ok;
    bool                      in_list;
    bool                      tx_failed;
} rs_rec_ctx_t;

static void rs_pb_on_start(void *vctx, uint32_t channels, uint32_t freq, uint16_t mode) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    (void)rs_win_audio_out_start(&ctx->out, channels, freq, mode);
}

static void rs_pb_on_stop(void *vctx) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    rs_win_audio_out_stop(&ctx->out);
}

static void rs_pb_on_mode(void *vctx, uint16_t mode) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    rs_win_audio_out_set_mode(&ctx->out, mode);
}

static void rs_pb_on_data(void *vctx, uint32_t time_ms, uint16_t mode, proven_mem_view_t payload) {
    (void)time_ms;
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    rs_win_audio_out_write(&ctx->out, mode, payload);
}

static void rs_pb_on_volume(void *vctx, uint8_t nchannels, const uint16_t *vol) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    rs_win_audio_out_set_volume(&ctx->out, rs_audio_volume_to_float(nchannels, vol));
}

static void rs_pb_on_mute(void *vctx, bool muted) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    rs_win_audio_out_set_mute(&ctx->out, muted);
}

static const rs_audio_playback_cbs_t k_pb_cbs = {
    .on_start = rs_pb_on_start,
    .on_stop = rs_pb_on_stop,
    .on_mode = rs_pb_on_mode,
    .on_data = rs_pb_on_data,
    .on_volume = rs_pb_on_volume,
    .on_mute = rs_pb_on_mute,
};

static proven_err_t rs_pb_dispatch_one(rs_pb_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);

static proven_err_t rs_pb_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_pb_dispatch_one((rs_pb_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_pb_dispatch_one(rs_pb_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_pb_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->pb_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;
    return rs_audio_playback_handle_msg(&ctx->st, msg_type, body, &k_pb_cbs, ctx);
}

static DWORD WINAPI rs_pb_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_owned = SUCCEEDED(hr_com);

    rs_pb_ctx_t ctx = { .s = s };
    rs_audio_playback_init(&ctx.st);
    rs_win_audio_out_init(&ctx.out, s->alloc);

    proven_err_t pb_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0 &&
           InterlockedCompareExchange(&s->pb_up, 0, 0) != 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->pb_ch, s->alloc, 25u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            pb_err = err;
            err_stage = "recv";
            break;
        }
        err = rs_pb_dispatch_one(&ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);

        EnterCriticalSection(&s->audio_lock);
        s->pb_st = ctx.st;
        LeaveCriticalSection(&s->audio_lock);

        if (!proven_is_ok(err)) {
            pb_err = err;
            err_stage = "handle";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
            break;
        }
    }

    if (!proven_is_ok(pb_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Playback] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_PLAYBACK, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(pb_err),
            proven_err_name(pb_err));
    }

    rs_win_audio_out_destroy(&ctx.out);
    if (com_owned) CoUninitialize();
    InterlockedExchange(&s->pb_up, 0);
    return 0u;
}

static void rs_rec_on_start(void *vctx, uint32_t channels, uint32_t freq) {
    rs_rec_ctx_t *ctx = (rs_rec_ctx_t *)vctx;
    uint16_t chosen = RS_SPICE_AUDIO_DATA_MODE_RAW;
    if (!rs_win_audio_in_start(&ctx->in, channels, freq, ctx->opus_ok, &chosen)) {
        ctx->st.started = false;
        return;
    }
    ctx->st.mode = chosen;
    uint32_t now_ms = (uint32_t)(GetTickCount64() & 0xffffffffULL);
    uint8_t mode_pkt[6];
    rs_audio_encode_record_mode(now_ms, chosen, mode_pkt);
    uint8_t mark_pkt[4];
    rs_audio_encode_record_start_mark(now_ms, mark_pkt);
    proven_net_deadline_t dl = proven_net_deadline_in(1000u);
    if (!proven_is_ok(rs_spice_channel_write_msg(
            &ctx->s->rec_ch, RS_SPICE_MSGC_RECORD_MODE,
            (proven_mem_view_t){ .ptr = mode_pkt, .size = sizeof(mode_pkt) }, dl)) ||
        !proven_is_ok(rs_spice_channel_write_msg(
            &ctx->s->rec_ch, RS_SPICE_MSGC_RECORD_START_MARK,
            (proven_mem_view_t){ .ptr = mark_pkt, .size = sizeof(mark_pkt) }, dl))) {
        ctx->tx_failed = true;
    }
}

static void rs_rec_on_stop(void *vctx) {
    rs_rec_ctx_t *ctx = (rs_rec_ctx_t *)vctx;
    rs_win_audio_in_stop(&ctx->in);
}

static void rs_rec_on_mute(void *vctx, bool muted) {
    rs_rec_ctx_t *ctx = (rs_rec_ctx_t *)vctx;
    rs_win_audio_in_set_mute(&ctx->in, muted);
}

static const rs_audio_record_cbs_t k_rec_cbs = {
    .on_start = rs_rec_on_start,
    .on_stop = rs_rec_on_stop,
    .on_mute = rs_rec_on_mute,
};

static proven_err_t rs_rec_dispatch_one(rs_rec_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);

static proven_err_t rs_rec_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_rec_dispatch_one((rs_rec_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_rec_dispatch_one(rs_rec_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_rec_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->rec_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;
    return rs_audio_record_handle_msg(&ctx->st, msg_type, body, &k_rec_cbs, ctx);
}

static DWORD WINAPI rs_rec_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_owned = SUCCEEDED(hr_com);

    rs_rec_ctx_t ctx = { .s = s, .opus_ok = s->rec_opus_cap };
    rs_audio_record_init(&ctx.st);
    rs_win_audio_in_init(&ctx.in, s->alloc);

    proven_result_mem_mut_t pbuf = s->alloc.alloc_fn(s->alloc.ctx, 32768u, 16u);
    proven_result_mem_mut_t mbuf = s->alloc.alloc_fn(s->alloc.ctx, 32768u, 16u);
    uint8_t *pkt_buf = proven_is_ok(pbuf.err) ? (uint8_t *)pbuf.value.ptr : nullptr;
    uint8_t *msg_buf = proven_is_ok(mbuf.err) ? (uint8_t *)mbuf.value.ptr : nullptr;

    proven_err_t rec_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;
    while (pkt_buf != nullptr && msg_buf != nullptr &&
           InterlockedCompareExchange(&s->stop_req, 0, 0) == 0 &&
           InterlockedCompareExchange(&s->rec_up, 0, 0) != 0) {
        if (ctx.st.started) {
            for (int n = 0; n < 4 && !ctx.tx_failed; ++n) {
                size_t pkt_len = 0u;
                if (!rs_win_audio_in_read_packet(&ctx.in, pkt_buf, 32760u, &pkt_len)) break;
                size_t msg_len = 0u;
                uint32_t ts = (uint32_t)(GetTickCount64() & 0xffffffffULL);
                if (proven_is_ok(rs_audio_encode_record_data(
                        ts, (proven_mem_view_t){ .ptr = pkt_buf, .size = pkt_len },
                        msg_buf, 32768u, &msg_len))) {
                    proven_err_t werr = rs_spice_channel_write_msg(
                        &s->rec_ch, RS_SPICE_MSGC_RECORD_DATA,
                        (proven_mem_view_t){ .ptr = msg_buf, .size = msg_len },
                        proven_net_deadline_in(1000u));
                    if (!proven_is_ok(werr)) {
                        rec_err = werr;
                        err_stage = "send";
                        ctx.tx_failed = true;
                        break;
                    }
                    ++ctx.st.packets_tx;
                    ctx.st.bytes_tx += (uint64_t)pkt_len;
                }
            }
            if (ctx.tx_failed) break;
        }

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->rec_ch, s->alloc, ctx.st.started ? 10u : 25u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) {
            EnterCriticalSection(&s->audio_lock);
            s->rec_st = ctx.st;
            LeaveCriticalSection(&s->audio_lock);
            continue;
        }
        if (!proven_is_ok(err)) {
            rec_err = err;
            err_stage = "recv";
            break;
        }
        err = rs_rec_dispatch_one(&ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);

        EnterCriticalSection(&s->audio_lock);
        s->rec_st = ctx.st;
        LeaveCriticalSection(&s->audio_lock);

        if (!proven_is_ok(err) || ctx.tx_failed) {
            rec_err = proven_is_ok(err) ? PROVEN_ERR_IO : err;
            err_stage = "handle";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
            break;
        }
    }

    if (!proven_is_ok(rec_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Record] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_RECORD, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(rec_err),
            proven_err_name(rec_err));
    }

    if (pkt_buf != nullptr) s->alloc.free_fn(s->alloc.ctx, pkt_buf);
    if (msg_buf != nullptr) s->alloc.free_fn(s->alloc.ctx, msg_buf);
    rs_win_audio_in_destroy(&ctx.in);
    if (com_owned) CoUninitialize();
    InterlockedExchange(&s->rec_up, 0);
    return 0u;
}

static proven_err_t rs_cur_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_cur_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_inp_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_inp_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_main_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_main_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_cur_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_cur_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->cur_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;

    EnterCriticalSection(&s->cursor_lock);
    err = rs_cursor_handle_msg(&s->cursor, msg_type, body);
    LeaveCriticalSection(&s->cursor_lock);
    if (proven_is_ok(err) && InterlockedExchange(&s->cursor_pending, 1) == 0) {
        rs_sess_post_ui(s, WM_APP_CURSOR_READY, 0, 0);
    }
    return err;
}

static proven_err_t rs_inp_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_inp_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->inp_ch, &hdr, body, proven_net_deadline_in(1000u), &handled);
    if (!proven_is_ok(err) || handled) return err;
    return rs_inputs_handle_msg(ctx->ist, msg_type, body);
}

static proven_err_t rs_main_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_main_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->main_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;

    switch (msg_type) {
    case RS_SPICE_MSG_MAIN_MOUSE_MODE:
        if (body.size >= 8u) {
            uint32_t cur_mode = rs_get_u32_le(body.ptr + 4u);
            InterlockedExchange(&s->abs_mouse, (cur_mode == 2u) ? 1 : 0);
        }
        break;

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED:
        EnterCriticalSection(&s->agent_lock);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_append_utf8("INFO", "[vdagent] Connected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS:
        EnterCriticalSection(&s->agent_lock);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        if (body.size >= 4u) {
            s->agent_server_tokens = rs_get_u32_le(body.ptr);
        }
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_appendf_utf8("INFO", "[vdagent] Connected (tokens=%u)",
                                (unsigned)((body.size >= 4u) ? rs_get_u32_le(body.ptr) : 0u));
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;

    case RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED: {
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        EnterCriticalSection(&s->agent_lock);
        s->agent_connected = false;
        s->agent_started = false;
        s->have_peer_caps = false;
        s->agent_peer_caps = 0u;
        s->agent_server_tokens = 0u;
        rs_agent_clear_tx_locked(s);
        rs_take_upload_close_locked(s, "Agent disconnected", &up_hf);
        rs_take_download_close_locked(s, true, "Agent disconnected", &dn_hf, dn_del);
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        rs_win_log_append_utf8("INFO", "[vdagent] Disconnected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;
    }

    case RS_SPICE_MSG_MAIN_AGENT_TOKEN:
        if (body.size >= 4u) {
            uint32_t tok = rs_get_u32_le(body.ptr);
            EnterCriticalSection(&s->agent_lock);
            if (UINT32_MAX - s->agent_server_tokens >= tok) {
                s->agent_server_tokens += tok;
            } else {
                s->agent_server_tokens = UINT32_MAX;
            }
            LeaveCriticalSection(&s->agent_lock);
        }
        break;

    case RS_SPICE_MSG_MAIN_AGENT_DATA: {
        proven_err_t aerr = rs_vdagent_rx_feed(&s->agent_rx, body, rs_agent_on_msg_cb, s);
        if (!proven_is_ok(aerr)) {
            rs_win_log_appendf_utf8("WARN", "[vdagent] Stream parse reset (%s)", proven_err_name(aerr));
        }
        EnterCriticalSection(&s->agent_lock);
        ++s->agent_client_tokens_pending;
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    default:
        break;
    }
    return PROVEN_OK;
}

static DWORD WINAPI rs_disp_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_codec_ctx_t *codec = nullptr;
    if (proven_is_ok(rs_win_codec_create(&codec)) && codec != nullptr) {
        EnterCriticalSection(&s->display_lock);
        s->codec = codec;
        s->disp.decode_jpeg_fn = rs_win_decode_jpeg;
        s->disp.decode_video_fn = rs_win_decode_video;
        s->disp.stream_destroy_fn = rs_win_codec_destroy_stream;
        s->disp.stream_destroy_all_fn = rs_win_codec_destroy_all_streams;
        s->disp.cb_ctx = codec;
        LeaveCriticalSection(&s->display_lock);
    }

    EnterCriticalSection(&s->agent_lock);
    rs_spice_image_compression_t pref_comp = s->settings.preferred_compression;
    LeaveCriticalSection(&s->agent_lock);

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(&s->disp_ch, (uint8_t)pref_comp, dl);
    }
    proven_err_t init_werr = rs_spice_display_send_init(
        &s->disp_ch, 1u, 16u * 1024u * 1024u, 1u, 0, dl);

    proven_err_t disp_err = proven_is_ok(init_werr) ? PROVEN_OK : init_werr;
    const char *err_stage = proven_is_ok(init_werr) ? "recv" : "init";
    uint16_t err_msg_type = 0u;
    uint8_t err_img_type = 0xffu;
    uint32_t err_msg_size = 0u;
    uint32_t last_w = 0u, last_h = 0u;
    uint32_t last_heads_gen = 0u;
    while (proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->disp_ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            disp_err = err;
            err_stage = "recv";
            break;
        }

        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->disp_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (!proven_is_ok(err)) {
            err_stage = "common";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
        } else if (!handled) {
            bool size_changed = false;
            bool heads_changed = false;
            EnterCriticalSection(&s->display_lock);
            err = rs_display_handle_msg(&s->disp, hdr.type, proven_mem_view_from_owned(body));
            if (proven_is_ok(err)) {
                const rs_surface_t *prim = rs_display_primary(&s->disp);
                uint32_t cw = (prim != nullptr) ? prim->width : 0u;
                uint32_t ch = (prim != nullptr) ? prim->height : 0u;
                if (cw != last_w || ch != last_h) {
                    last_w = cw;
                    last_h = ch;
                    size_changed = true;
                }
                if (s->disp.heads_generation != last_heads_gen) {
                    last_heads_gen = s->disp.heads_generation;
                    heads_changed = true;
                }
            } else {
                err_stage = "decode";
                err_msg_type = (s->disp.stats.last_error_msg_type != 0u)
                    ? s->disp.stats.last_error_msg_type
                    : hdr.type;
                err_img_type = s->disp.stats.last_error_img_type;
                err_msg_size = hdr.size;
            }
            LeaveCriticalSection(&s->display_lock);
            if (proven_is_ok(err) && size_changed && last_w > 0u && last_h > 0u) {
                rs_win_log_appendf_utf8("INFO", "[Display] Primary surface %ux%u",
                                        (unsigned)last_w, (unsigned)last_h);
                /* Check forced guest resolution enforcement (capped attempts + cooldown) */
                bool retry_force = false;
                uint32_t fw = 0u, fh = 0u;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && s->settings.force_resolution) {
                    fw = s->settings.forced_width;
                    fh = s->settings.forced_height;
                    if (last_w == fw && last_h == fh) {
                        s->forced_attempts = 0u;
                    } else {
                        uint64_t now = GetTickCount64();
                        if (fw != s->last_forced_w || fh != s->last_forced_h) {
                            s->last_forced_w = fw;
                            s->last_forced_h = fh;
                            s->forced_attempts = 0u;
                        }
                        if (s->forced_attempts < 3u && (now - s->last_forced_ms) >= 2000u) {
                            ++s->forced_attempts;
                            s->last_forced_ms = now;
                            s->pending_mon_w = fw;
                            s->pending_mon_h = fh;
                            s->pending_mon_cfg = true;
                            retry_force = true;
                        }
                    }
                }
                LeaveCriticalSection(&s->agent_lock);
                if (retry_force) {
                    rs_win_log_appendf_utf8("INFO", "[vdagent] Re-sending forced resolution %ux%u",
                                            (unsigned)fw, (unsigned)fh);
                }
            }
            if (proven_is_ok(err)) {
                if (size_changed) {
                    rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
                }
                if (heads_changed || size_changed) {
                    rs_sess_post_ui(s, WM_APP_MONITORS_CHANGED, 0, 0);
                }
                if (InterlockedExchange(&s->frame_pending, 1) == 0) {
                    rs_sess_post_ui(s, WM_APP_FRAME_READY, 0, 0);
                }
            }
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            disp_err = err;
            if (err_msg_type == 0u) {
                err_msg_type = hdr.type;
                err_msg_size = hdr.size;
            }
            break;
        }
    }

    if (!proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        char emsg[384];
        if (err_msg_type != 0u && err_img_type != 0xffu) {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s failed on %s (msg=%u, img=%s(%u), size=%u bytes): %s [%s]",
                     err_stage,
                     rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg_type),
                     (unsigned)err_msg_type,
                     rs_spice_image_type_name(err_img_type),
                     (unsigned)err_img_type,
                     (unsigned)err_msg_size,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        } else if (err_msg_type != 0u) {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s failed on %s (msg=%u, size=%u bytes): %s [%s]",
                     err_stage,
                     rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg_type),
                     (unsigned)err_msg_type,
                     (unsigned)err_msg_size,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        } else {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s stream error: %s [%s]",
                     err_stage,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        }
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->stop_req, 1);
        if (s->input_event != nullptr) SetEvent(s->input_event);
    }

    EnterCriticalSection(&s->display_lock);
    s->disp.decode_jpeg_fn = nullptr;
    s->disp.decode_video_fn = nullptr;
    s->disp.stream_destroy_fn = nullptr;
    s->disp.stream_destroy_all_fn = nullptr;
    s->disp.cb_ctx = nullptr;
    rs_win_codec_ctx_t *old_c = s->codec;
    s->codec = nullptr;
    LeaveCriticalSection(&s->display_lock);
    if (old_c != nullptr) rs_win_codec_destroy(old_c);
    InterlockedExchange(&s->disp_up, 0);
    return 0u;
}

typedef struct {
    rs_win_session_t *s;
} rs_wd_thread_ctx_t;

static proven_err_t rs_wd_tx_cb(void *vctx, proven_mem_view_t mux_frame) {
    rs_wd_thread_ctx_t *wctx = (rs_wd_thread_ctx_t *)vctx;
    return rs_spice_channel_write_msg(
        &wctx->s->webdav_ch, RS_SPICE_MSGC_SPICEVMC_DATA,
        mux_frame, proven_net_deadline_in(5000u));
}

typedef struct {
    rs_webdav_server_t *srv;
} rs_wd_demux_ctx_t;

static proven_err_t rs_wd_demux_cb(void *vctx, int64_t client_id, proven_mem_view_t payload) {
    rs_wd_demux_ctx_t *dctx = (rs_wd_demux_ctx_t *)vctx;
    return rs_webdav_server_on_frame(dctx->srv, client_id, payload);
}

static DWORD WINAPI rs_webdav_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    char share_dir[RS_PROFILE_CA_CAP];
    bool readonly = true;
    EnterCriticalSection(&s->agent_lock);
    snprintf(share_dir, sizeof(share_dir), "%s", s->settings.webdav_share_dir);
    readonly = s->settings.webdav_readonly;
    LeaveCriticalSection(&s->agent_lock);

    rs_win_webdav_fs_t *fs_ctx = nullptr;
    rs_webdav_fs_t fs_vtable = { 0 };
    if (!rs_win_webdav_fs_open(share_dir, &fs_ctx, &fs_vtable)) {
        rs_win_log_appendf_utf8("WARN", "[WebDAV] Cannot open share directory: %s", share_dir);
        InterlockedExchange(&s->webdav_up, 0);
        return 0u;
    }

    rs_wd_thread_ctx_t tx_ctx = { .s = s };
    rs_webdav_server_t srv;
    rs_webdav_server_init(&srv, s->alloc, &fs_vtable, readonly, rs_wd_tx_cb, &tx_ctx);
    rs_webdav_demux_t demux;
    rs_webdav_demux_init(&demux, s->alloc);
    rs_wd_demux_ctx_t dctx = { .srv = &srv };

    uint8_t ev_open = RS_SPICE_PORT_EVENT_OPENED;
    (void)rs_spice_channel_write_msg(
        &s->webdav_ch, RS_SPICE_MSGC_PORT_EVENT,
        (proven_mem_view_t){ .ptr = &ev_open, .size = 1u },
        proven_net_deadline_in(3000u));

    proven_err_t wd_err = PROVEN_OK;
    while (proven_is_ok(wd_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->webdav_ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            wd_err = err;
            break;
        }
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->webdav_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (proven_is_ok(err) && !handled) {
            if (hdr.type == RS_SPICE_MSG_PORT_INIT) {
                char pname[128];
                bool opened = false;
                if (proven_is_ok(rs_spice_port_parse_init(
                        proven_mem_view_from_owned(body), pname, sizeof(pname), &opened))) {
                    rs_win_log_appendf_utf8("INFO", "[WebDAV] Port init: %s (opened=%u)",
                                            pname, (unsigned)opened);
                }
            } else if (hdr.type == RS_SPICE_MSG_SPICEVMC_DATA) {
                err = rs_webdav_demux_feed(
                    &demux, proven_mem_view_from_owned(body), rs_wd_demux_cb, &dctx);
                InterlockedExchange(&s->webdav_reqs, (LONG)srv.req_count);
            }
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            wd_err = err;
            break;
        }
    }

    if (!proven_is_ok(wd_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8("WARN", "[WebDAV] Channel closed: %s [%s]",
                                proven_err_message(wd_err), proven_err_name(wd_err));
    }

    rs_webdav_demux_destroy(&demux);
    rs_webdav_server_destroy(&srv);
    rs_win_webdav_fs_close(fs_ctx);
    InterlockedExchange(&s->webdav_up, 0);
    return 0u;
}

static DWORD WINAPI rs_scard_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_scard_ctx_t *sc = nullptr;
    if (!rs_win_scard_create(&sc) || sc == nullptr) {
        rs_win_log_append_utf8("WARN", "[Smartcard] Windows PC/SC (winscard.dll) unavailable");
        InterlockedExchange(&s->scard_up, 0);
        return 0u;
    }

    uint32_t rcnt = 0u;
    rs_win_scard_sync_readers(sc, &s->scard_ch, &rcnt);
    InterlockedExchange(&s->scard_readers, (LONG)rcnt);
    uint64_t last_poll_ms = GetTickCount64();

    proven_err_t sc_err = PROVEN_OK;
    while (proven_is_ok(sc_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        uint64_t now = GetTickCount64();
        if (now - last_poll_ms >= 500u) {
            last_poll_ms = now;
            rs_win_scard_sync_readers(sc, &s->scard_ch, &rcnt);
            InterlockedExchange(&s->scard_readers, (LONG)rcnt);
        }

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->scard_ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            sc_err = err;
            break;
        }
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->scard_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (proven_is_ok(err) && !handled && hdr.type == RS_SPICE_MSG_SMARTCARD_DATA) {
            err = rs_win_scard_handle_msg(sc, &s->scard_ch, proven_mem_view_from_owned(body));
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            sc_err = err;
            break;
        }
    }

    if (!proven_is_ok(sc_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8("WARN", "[Smartcard] Channel closed: %s [%s]",
                                proven_err_message(sc_err), proven_err_name(sc_err));
    }

    rs_win_scard_destroy(sc);
    InterlockedExchange(&s->scard_readers, 0);
    InterlockedExchange(&s->scard_up, 0);
    return 0u;
}

typedef struct {
    rs_win_usb_slot_t     *slot;
    rs_win_usbdk_handle_t *dk;
    uint32_t               peer_caps;
    bool                   have_hello;
} rs_usb_slot_ctx_t;

static proven_err_t rs_usb_send_pkt(
    rs_win_usb_slot_t *slot,
    uint32_t type,
    uint64_t id,
    proven_mem_view_t thdr,
    proven_mem_view_t data) {
    size_t hdr_bytes = RS_USB_HDR32_BYTES;
    size_t total = hdr_bytes + thdr.size + data.size;
    if (total > RS_USB_MAX_PKT_BYTES + hdr_bytes) return PROVEN_ERR_OUT_OF_BOUNDS;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (buf == nullptr) return PROVEN_ERR_NOMEM;
    size_t out_len = 0u;
    proven_err_t err = rs_usb_encode_packet(
        false, type, id, thdr, data, buf, total, &out_len);
    if (proven_is_ok(err)) {
        err = rs_spice_channel_write_msg(
            &slot->ch, RS_SPICE_MSGC_SPICEVMC_DATA,
            (proven_mem_view_t){ .ptr = buf, .size = out_len },
            proven_net_deadline_in(5000u));
    }
    free(buf);
    return err;
}

static proven_err_t rs_usb_pkt_cb(
    void *vctx,
    uint32_t pkt_type,
    uint64_t pkt_id,
    proven_mem_view_t body) {
    rs_usb_slot_ctx_t *uc = (rs_usb_slot_ctx_t *)vctx;
    rs_win_usb_slot_t *slot = uc->slot;
    bool with_32len = ((uc->peer_caps & (1u << RS_USB_CAP_32BITS_BULK_LENGTH)) != 0u);

    switch (pkt_type) {
    case RS_USB_REDIR_HELLO: {
        char ver[65];
        uint32_t pcaps = 0u;
        if (proven_is_ok(rs_usb_parse_hello(body, ver, sizeof(ver), &pcaps))) {
            uc->peer_caps = pcaps;
            uc->have_hello = true;
            rs_win_log_appendf_utf8("INFO", "[USB#%u] Peer hello: %s (caps=0x%x)",
                                    (unsigned)slot->channel_id, ver, (unsigned)pcaps);
        }
        break;
    }
    case RS_USB_REDIR_CONTROL_PACKET: {
        rs_usb_control_hdr_t ch = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_control_hdr(body, &ch, &data))) break;
        uint8_t *dbuf = (ch.length > 0u) ? (uint8_t *)calloc(1u, ch.length) : nullptr;
        uint16_t xfer_len = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        bool is_in = ((ch.requesttype & 0x80u) != 0u);
        if (uc->dk != nullptr && (ch.length == 0u || dbuf != nullptr)) {
            if (!is_in && ch.length > 0u && data.size >= ch.length) {
                memcpy(dbuf, data.ptr, ch.length);
            }
            status = rs_win_usbdk_control(
                uc->dk, ch.endpoint, ch.requesttype, ch.request,
                ch.value, ch.index, dbuf, ch.length, &xfer_len);
        }
        rs_usb_control_hdr_t rh = ch;
        rh.status = status;
        rh.length = (status == RS_USB_REDIR_SUCCESS) ? xfer_len : 0u;
        uint8_t rhb[10];
        (void)rs_usb_encode_control_hdr(&rh, rhb);
        proven_mem_view_t rdata = (is_in && rh.length > 0u && dbuf != nullptr)
            ? (proven_mem_view_t){ .ptr = dbuf, .size = rh.length }
            : (proven_mem_view_t){ .ptr = nullptr, .size = 0u };
        proven_err_t werr = rs_usb_send_pkt(
            slot, RS_USB_REDIR_CONTROL_PACKET, pkt_id,
            (proven_mem_view_t){ .ptr = rhb, .size = sizeof(rhb) }, rdata);
        free(dbuf);
        return werr;
    }
    case RS_USB_REDIR_BULK_PACKET: {
        rs_usb_bulk_hdr_t bh = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_bulk_hdr(body, with_32len, &bh, &data))) break;
        if (bh.length > RS_USB_MAX_PKT_BYTES - 32u) return PROVEN_ERR_OUT_OF_BOUNDS;
        uint8_t *dbuf = (bh.length > 0u) ? (uint8_t *)calloc(1u, bh.length) : nullptr;
        uint32_t xfer_len = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        bool is_in = ((bh.endpoint & 0x80u) != 0u);
        if (uc->dk != nullptr && (bh.length == 0u || dbuf != nullptr)) {
            if (!is_in && bh.length > 0u && data.size >= bh.length) {
                memcpy(dbuf, data.ptr, bh.length);
            }
            status = rs_win_usbdk_pipe_xfer(
                uc->dk, bh.endpoint, RS_USB_EP_TYPE_BULK, dbuf, bh.length, &xfer_len);
        }
        rs_usb_bulk_hdr_t rh = bh;
        rh.status = status;
        rh.length = (status == RS_USB_REDIR_SUCCESS) ? xfer_len : 0u;
        uint8_t rhb[10];
        size_t rhlen = 0u;
        (void)rs_usb_encode_bulk_hdr(&rh, with_32len, rhb, sizeof(rhb), &rhlen);
        proven_mem_view_t rdata = (is_in && rh.length > 0u && dbuf != nullptr)
            ? (proven_mem_view_t){ .ptr = dbuf, .size = rh.length }
            : (proven_mem_view_t){ .ptr = nullptr, .size = 0u };
        proven_err_t werr = rs_usb_send_pkt(
            slot, RS_USB_REDIR_BULK_PACKET, pkt_id,
            (proven_mem_view_t){ .ptr = rhb, .size = rhlen }, rdata);
        free(dbuf);
        return werr;
    }
    case RS_USB_REDIR_INTERRUPT_PACKET: {
        rs_usb_interrupt_hdr_t ih = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_interrupt_hdr(body, &ih, &data))) break;
        uint8_t *dbuf = (ih.length > 0u) ? (uint8_t *)calloc(1u, ih.length) : nullptr;
        uint32_t xfer_len = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        bool is_in = ((ih.endpoint & 0x80u) != 0u);
        if (uc->dk != nullptr && (ih.length == 0u || dbuf != nullptr)) {
            if (!is_in && ih.length > 0u && data.size >= ih.length) {
                memcpy(dbuf, data.ptr, ih.length);
            }
            status = rs_win_usbdk_pipe_xfer(
                uc->dk, ih.endpoint, RS_USB_EP_TYPE_INTERRUPT, dbuf, ih.length, &xfer_len);
        }
        rs_usb_interrupt_hdr_t rh = ih;
        rh.status = status;
        rh.length = (status == RS_USB_REDIR_SUCCESS && xfer_len <= UINT16_MAX)
            ? (uint16_t)xfer_len : 0u;
        uint8_t rhb[4];
        (void)rs_usb_encode_interrupt_hdr(&rh, rhb);
        proven_mem_view_t rdata = (is_in && rh.length > 0u && dbuf != nullptr)
            ? (proven_mem_view_t){ .ptr = dbuf, .size = rh.length }
            : (proven_mem_view_t){ .ptr = nullptr, .size = 0u };
        proven_err_t werr = rs_usb_send_pkt(
            slot, RS_USB_REDIR_INTERRUPT_PACKET, pkt_id,
            (proven_mem_view_t){ .ptr = rhb, .size = sizeof(rhb) }, rdata);
        free(dbuf);
        return werr;
    }
    case RS_USB_REDIR_SET_CONFIGURATION: {
        uint8_t cfg = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x00u, 0x09u, cfg, 0u, nullptr, 0u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t cs[2];
        (void)rs_usb_encode_config_status(st, cfg, cs);
        return rs_usb_send_pkt(
            slot, RS_USB_REDIR_CONFIGURATION_STATUS, pkt_id,
            (proven_mem_view_t){ .ptr = cs, .size = sizeof(cs) },
            (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
    }
    case RS_USB_REDIR_GET_CONFIGURATION: {
        uint8_t cfg = 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x80u, 0x08u, 0u, 0u, &cfg, 1u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t cs[2];
        (void)rs_usb_encode_config_status(st, cfg, cs);
        return rs_usb_send_pkt(
            slot, RS_USB_REDIR_CONFIGURATION_STATUS, pkt_id,
            (proven_mem_view_t){ .ptr = cs, .size = sizeof(cs) },
            (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
    }
    case RS_USB_REDIR_SET_ALT_SETTING: {
        uint8_t iface = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t alt = (body.size >= 2u) ? body.ptr[1] : 0u;
        uint8_t st = (uc->dk != nullptr && rs_win_usbdk_set_alt(uc->dk, iface, alt))
            ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_IOERROR;
        uint8_t as[3];
        (void)rs_usb_encode_alt_status(st, iface, alt, as);
        return rs_usb_send_pkt(
            slot, RS_USB_REDIR_ALT_SETTING_STATUS, pkt_id,
            (proven_mem_view_t){ .ptr = as, .size = sizeof(as) },
            (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
    }
    case RS_USB_REDIR_GET_ALT_SETTING: {
        uint8_t iface = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t alt = 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x81u, 0x0au, 0u, iface, &alt, 1u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t as[3];
        (void)rs_usb_encode_alt_status(st, iface, alt, as);
        return rs_usb_send_pkt(
            slot, RS_USB_REDIR_ALT_SETTING_STATUS, pkt_id,
            (proven_mem_view_t){ .ptr = as, .size = sizeof(as) },
            (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
    }
    case RS_USB_REDIR_RESET:
        if (uc->dk != nullptr) (void)rs_win_usbdk_reset(uc->dk);
        break;
    default:
        break;
    }
    return PROVEN_OK;
}

static DWORD WINAPI rs_usb_slot_thread_fn(LPVOID param) {
    rs_win_usb_slot_t *slot = (rs_win_usb_slot_t *)param;
    rs_win_session_t *s = slot->parent;

    rs_usb_parser_t parser;
    rs_usb_parser_init(&parser, s->alloc, false);
    rs_usb_slot_ctx_t uctx = { .slot = slot };

    uint32_t our_caps =
        (1u << RS_USB_CAP_CONNECT_DEVICE_VERSION) |
        (1u << RS_USB_CAP_DEVICE_DISCONNECT_ACK) |
        (1u << RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE) |
        (1u << RS_USB_CAP_32BITS_BULK_LENGTH);
    uint8_t hbuf[68];
    size_t hlen = 0u;
    if (proven_is_ok(rs_usb_encode_hello("rubraspice 0.1", our_caps, hbuf, sizeof(hbuf), &hlen))) {
        (void)rs_usb_send_pkt(
            slot, RS_USB_REDIR_HELLO, 0u,
            (proven_mem_view_t){ .ptr = hbuf, .size = hlen },
            (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
    }

    proven_err_t usb_err = PROVEN_OK;
    while (proven_is_ok(usb_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        bool do_detach = false, do_attach = false;
        rs_win_usb_dev_t attach_dev = { 0 };
        EnterCriticalSection(&slot->lock);
        if (slot->cmd_detach) {
            slot->cmd_detach = false;
            do_detach = true;
        }
        if (slot->cmd_attach) {
            slot->cmd_attach = false;
            do_attach = true;
            attach_dev = slot->pending_dev;
        }
        LeaveCriticalSection(&slot->lock);

        if ((do_detach || do_attach) && uctx.dk != nullptr) {
            (void)rs_usb_send_pkt(
                slot, RS_USB_REDIR_DEVICE_DISCONNECT, 0u,
                (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
                (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
            rs_win_usbdk_close(uctx.dk);
            uctx.dk = nullptr;
            EnterCriticalSection(&slot->lock);
            slot->attached = false;
            memset(&slot->dev, 0, sizeof(slot->dev));
            LeaveCriticalSection(&slot->lock);
            rs_win_log_appendf_utf8("INFO", "[USB#%u] Detached device", (unsigned)slot->channel_id);
        }

        if (do_attach) {
            uint8_t cfg_desc[4096];
            size_t cfg_len = 0u;
            uctx.dk = rs_win_usbdk_open(&attach_dev, cfg_desc, sizeof(cfg_desc), &cfg_len);
            if (uctx.dk != nullptr) {
                rs_usb_iface_info_t ifaces = { 0 };
                rs_usb_ep_info_t eps;
                rs_usb_ep_info_init(&eps);
                if (cfg_len > 0u) {
                    (void)rs_usb_parse_config_desc(
                        (proven_mem_view_t){ .ptr = cfg_desc, .size = cfg_len }, &ifaces, &eps);
                }
                uint8_t ibuf[132], ebuf[160], cbuf[10];
                size_t ilen = 0u, elen = 0u, clen = 0u;
                if (proven_is_ok(rs_usb_encode_interface_info(&ifaces, ibuf, sizeof(ibuf), &ilen))) {
                    (void)rs_usb_send_pkt(
                        slot, RS_USB_REDIR_INTERFACE_INFO, 0u,
                        (proven_mem_view_t){ .ptr = ibuf, .size = ilen },
                        (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
                }
                bool with_mps = ((uctx.peer_caps & (1u << RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE)) != 0u) ||
                                !uctx.have_hello;
                if (proven_is_ok(rs_usb_encode_ep_info(&eps, with_mps, ebuf, sizeof(ebuf), &elen))) {
                    (void)rs_usb_send_pkt(
                        slot, RS_USB_REDIR_EP_INFO, 0u,
                        (proven_mem_view_t){ .ptr = ebuf, .size = elen },
                        (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
                }
                rs_usb_dev_connect_t dc = {
                    .speed = attach_dev.speed,
                    .device_class = attach_dev.dev_class,
                    .device_subclass = attach_dev.dev_subclass,
                    .device_protocol = attach_dev.dev_protocol,
                    .vendor_id = attach_dev.vid,
                    .product_id = attach_dev.pid,
                    .device_version_bcd = attach_dev.bcd_device,
                };
                bool with_bcd = ((uctx.peer_caps & (1u << RS_USB_CAP_CONNECT_DEVICE_VERSION)) != 0u) ||
                                !uctx.have_hello;
                if (proven_is_ok(rs_usb_encode_device_connect(&dc, with_bcd, cbuf, sizeof(cbuf), &clen))) {
                    (void)rs_usb_send_pkt(
                        slot, RS_USB_REDIR_DEVICE_CONNECT, 0u,
                        (proven_mem_view_t){ .ptr = cbuf, .size = clen },
                        (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
                }
                EnterCriticalSection(&slot->lock);
                slot->attached = true;
                slot->dev = attach_dev;
                LeaveCriticalSection(&slot->lock);
                rs_win_log_appendf_utf8("INFO", "[USB#%u] Redirecting %04x:%04x",
                                        (unsigned)slot->channel_id,
                                        (unsigned)attach_dev.vid, (unsigned)attach_dev.pid);
            } else {
                rs_win_log_appendf_utf8("WARN", "[USB#%u] Failed to open %04x:%04x via UsbDk",
                                        (unsigned)slot->channel_id,
                                        (unsigned)attach_dev.vid, (unsigned)attach_dev.pid);
            }
        }

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &slot->ch, s->alloc, 25u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            usb_err = err;
            break;
        }
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &slot->ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (proven_is_ok(err) && !handled && hdr.type == RS_SPICE_MSG_SPICEVMC_DATA) {
            err = rs_usb_parser_feed(&parser, proven_mem_view_from_owned(body), rs_usb_pkt_cb, &uctx);
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            usb_err = err;
            break;
        }
    }

    if (uctx.dk != nullptr) {
        rs_win_usbdk_close(uctx.dk);
        uctx.dk = nullptr;
    }
    EnterCriticalSection(&slot->lock);
    slot->attached = false;
    memset(&slot->dev, 0, sizeof(slot->dev));
    LeaveCriticalSection(&slot->lock);
    rs_usb_parser_destroy(&parser);
    InterlockedExchange(&slot->up, 0);
    return 0u;
}

static DWORD WINAPI rs_extra_disp_thread_fn(LPVOID param) {
    rs_win_extra_disp_t *ed = (rs_win_extra_disp_t *)param;
    rs_win_session_t *s = ed->parent;

    rs_win_codec_ctx_t *codec = nullptr;
    if (proven_is_ok(rs_win_codec_create(&codec)) && codec != nullptr) {
        EnterCriticalSection(&ed->lock);
        ed->codec = codec;
        ed->disp.decode_jpeg_fn = rs_win_decode_jpeg;
        ed->disp.decode_video_fn = rs_win_decode_video;
        ed->disp.stream_destroy_fn = rs_win_codec_destroy_stream;
        ed->disp.stream_destroy_all_fn = rs_win_codec_destroy_all_streams;
        ed->disp.cb_ctx = codec;
        LeaveCriticalSection(&ed->lock);
    }

    EnterCriticalSection(&s->agent_lock);
    rs_spice_image_compression_t pref_comp = s->settings.preferred_compression;
    LeaveCriticalSection(&s->agent_lock);

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((ed->ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(&ed->ch, (uint8_t)pref_comp, dl);
    }
    proven_err_t init_werr = rs_spice_display_send_init(
        &ed->ch, 1u, 16u * 1024u * 1024u, 1u, 0, dl);

    proven_err_t disp_err = proven_is_ok(init_werr) ? PROVEN_OK : init_werr;
    uint32_t last_w = 0u, last_h = 0u;
    uint32_t last_heads_gen = 0u;
    while (proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &ed->ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            disp_err = err;
            break;
        }

        bool handled = false;
        err = rs_spice_channel_handle_common(
            &ed->ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (proven_is_ok(err) && !handled) {
            bool size_changed = false;
            bool heads_changed = false;
            EnterCriticalSection(&ed->lock);
            err = rs_display_handle_msg(&ed->disp, hdr.type, proven_mem_view_from_owned(body));
            if (proven_is_ok(err)) {
                const rs_surface_t *prim = rs_display_primary(&ed->disp);
                uint32_t cw = (prim != nullptr) ? prim->width : 0u;
                uint32_t ch = (prim != nullptr) ? prim->height : 0u;
                if (cw != last_w || ch != last_h) {
                    last_w = cw;
                    last_h = ch;
                    size_changed = true;
                }
                if (ed->disp.heads_generation != last_heads_gen) {
                    last_heads_gen = ed->disp.heads_generation;
                    heads_changed = true;
                }
            }
            LeaveCriticalSection(&ed->lock);
            if (proven_is_ok(err)) {
                if (size_changed) {
                    rs_win_log_appendf_utf8("INFO", "[Display#%u] Primary surface %ux%u",
                                            (unsigned)ed->channel_id, (unsigned)last_w, (unsigned)last_h);
                }
                if (size_changed || heads_changed) {
                    rs_sess_post_ui(s, WM_APP_MONITORS_CHANGED, (WPARAM)ed->channel_id, 0);
                }
                if (InterlockedExchange(&ed->frame_pending, 1) == 0) {
                    rs_sess_post_ui(s, WM_APP_FRAME_READY, (WPARAM)ed->channel_id, 0);
                }
            }
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            disp_err = err;
            break;
        }
    }

    if (!proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8("WARN", "[Display#%u] Channel closed: %s [%s]",
                                (unsigned)ed->channel_id,
                                proven_err_message(disp_err),
                                proven_err_name(disp_err));
    }

    EnterCriticalSection(&ed->lock);
    ed->disp.decode_jpeg_fn = nullptr;
    ed->disp.decode_video_fn = nullptr;
    ed->disp.stream_destroy_fn = nullptr;
    ed->disp.stream_destroy_all_fn = nullptr;
    ed->disp.cb_ctx = nullptr;
    rs_win_codec_ctx_t *old_c = ed->codec;
    ed->codec = nullptr;
    LeaveCriticalSection(&ed->lock);
    if (old_c != nullptr) rs_win_codec_destroy(old_c);
    InterlockedExchange(&ed->up, 0);
    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_sess_post_ui(s, WM_APP_MONITORS_CHANGED, (WPARAM)ed->channel_id, 0);
    }
    return 0u;
}

static DWORD WINAPI rs_cursor_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_ch_ctx_t ctx = { .s = s };
    proven_err_t cur_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->cur_ch, s->alloc, 50u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            cur_err = err;
            err_stage = "recv";
            break;
        }

        err = rs_cur_dispatch_one(&ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            cur_err = err;
            err_stage = "handle";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
            break;
        }
    }
    if (!proven_is_ok(cur_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Cursor] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_CURSOR, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(cur_err),
            proven_err_name(cur_err));
    }
    InterlockedExchange(&s->cur_up, 0);
    return 0u;
}

static proven_err_t rs_inp_exec_cmd(
    rs_win_session_t *s,
    rs_input_tracker_t *trk,
    const rs_win_input_cmd_t *cmd) {
    proven_net_deadline_t dl = proven_net_deadline_in(1000u);
    switch (cmd->kind) {
    case RS_INP_CMD_KEY_DOWN:
        rs_input_tracker_on_key(trk, cmd->u1, true);
        return rs_inputs_send_key_down(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_KEY_UP:
        rs_input_tracker_on_key(trk, cmd->u1, false);
        return rs_inputs_send_key_up(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_KEY_MODIFIERS:
        return rs_inputs_send_key_modifiers(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_MOUSE_POS:
        return rs_inputs_send_mouse_position(&s->inp_ch, cmd->u1, cmd->u2, trk->mouse_buttons_mask, cmd->u8, dl);
    case RS_INP_CMD_MOUSE_MOTION:
        return rs_inputs_send_mouse_motion(&s->inp_ch, cmd->dx, cmd->dy, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_MOUSE_PRESS:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, true);
        return rs_inputs_send_mouse_press(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_MOUSE_RELEASE:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, false);
        return rs_inputs_send_mouse_release(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_CTRL_ALT_DEL:
        return rs_inputs_send_ctrl_alt_del(&s->inp_ch, dl);
    case RS_INP_CMD_RELEASE_ALL:
        return rs_input_tracker_release_all(trk, &s->inp_ch, dl);
    default:
        return PROVEN_OK;
    }
}

static DWORD WINAPI rs_inp_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_inputs_state_t ist;
    rs_inputs_state_init(&ist);
    rs_input_tracker_t trk;
    rs_input_tracker_init(&trk);

    proven_err_t inp_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;

    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)WaitForSingleObject(s->input_event, 10u);

        while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
            rs_win_input_cmd_t cmd;
            bool has = false;
            EnterCriticalSection(&s->input_lock);
            if (s->inp_count > 0u) {
                cmd = s->inp_q[s->inp_head];
                s->inp_head = (s->inp_head + 1u) % RS_WIN_INP_Q_CAP;
                --s->inp_count;
                has = true;
            }
            LeaveCriticalSection(&s->input_lock);
            if (!has) break;
            proven_err_t werr = rs_inp_exec_cmd(s, &trk, &cmd);
            if (!proven_is_ok(werr)) {
                inp_err = werr;
                err_stage = "send";
                goto inp_done;
            }
        }

        if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) break;

        rs_win_ch_ctx_t inp_ctx = { .s = s, .ist = &ist };
        for (int burst = 0; burst < 4; ++burst) {
            rs_spice_msg_hdr_t hdr;
            proven_mem_t body;
            proven_err_t err = rs_spice_channel_poll_msg(
                &s->inp_ch, s->alloc, 5u, 1000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                inp_err = err;
                err_stage = "recv";
                goto inp_done;
            }
            err = rs_inp_dispatch_one(&inp_ctx, hdr.type, proven_mem_view_from_owned(body));
            if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
            if (!proven_is_ok(err)) {
                inp_err = err;
                err_stage = "handle";
                err_msg_type = hdr.type;
                err_msg_size = hdr.size;
                goto inp_done;
            }
        }
    }

inp_done:
    if (!proven_is_ok(inp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Inputs] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_INPUTS, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(inp_err),
            proven_err_name(inp_err));
    }
    if (proven_is_ok(inp_err)) {
        (void)rs_input_tracker_release_all(&trk, &s->inp_ch, proven_net_deadline_in(250u));
    }
    InterlockedExchange(&s->inp_up, 0);
    return 0u;
}

typedef struct {
    rs_win_session_t     *s;
    proven_net_deadline_t dl;
    rs_spice_main_init_t *minit;
    bool                 *got_init;
    uint16_t             *last_type;
    uint32_t             *last_size;
} rs_main_init_wait_ctx_t;

static proven_err_t rs_main_init_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_main_init_wait_ctx_t *wctx = (rs_main_init_wait_ctx_t *)vctx;
    *wctx->last_type = sub_type;
    *wctx->last_size = (uint32_t)sub_body.size;
    rs_spice_msg_hdr_t shdr = { .type = sub_type, .size = (uint32_t)sub_body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &wctx->s->main_ch, &shdr, sub_body, wctx->dl, &handled);
    if (proven_is_ok(err) && !handled && sub_type == RS_SPICE_MSG_MAIN_INIT) {
        err = rs_spice_parse_main_init(sub_body, wctx->minit);
        if (proven_is_ok(err)) {
            *wctx->got_init = true;
        }
    }
    return err;
}

static void rs_main_cleanup_creds(rs_win_session_t *s, proven_mem_t *ca_pem) {
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    if (ca_pem != nullptr && ca_pem->size > 0u) {
        s->alloc.free_fn(s->alloc.ctx, ca_pem->ptr);
        *ca_pem = (proven_mem_t){ 0 };
    }
}

static DWORD WINAPI rs_main_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_log_appendf_utf8(
        "INFO",
        "Connecting to %s:%u (TLS=%s, CA=%s)",
        s->profile.host,
        (unsigned)s->profile.port,
        s->profile.use_tls ? "on" : "off",
        (s->profile.ca_path[0] != '\0') ? s->profile.ca_path : "<system>");

    proven_mem_t ca_pem = { 0 };
    if (s->profile.use_tls && s->profile.ca_path[0] != '\0') {
        DWORD ca_werr = 0u;
        if (!rs_load_ca_file(s->alloc, s->profile.ca_path, &ca_pem, &ca_werr)) {
            rs_main_cleanup_creds(s, nullptr);
            char emsg[384];
            snprintf(emsg, sizeof(emsg),
                     "[TLS] Failed to read CA file \"%s\" (Win32 error %lu)",
                     s->profile.ca_path, (unsigned long)ca_werr);
            emsg[sizeof(emsg) - 1u] = '\0';
            rs_win_log_append_utf8("ERROR", emsg);
            rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
            return 0u;
        }
    }

    rs_spice_diag_t diag = { 0 };
    rs_spice_connect_options_t opt = {
        .host = proven_u8str_view_from_cstr(s->profile.host),
        .port = s->profile.port,
        .username = proven_u8str_view_from_cstr(s->temp_username),
        .password = proven_u8str_view_from_cstr(s->temp_password),
        .connection_id = 0u,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0u,
        .channel_caps = (1u << RS_SPICE_MAIN_CAP_AGENT_CONNECTED_TOKENS),
        .timeout_ms = 5000u,
        .use_tls = s->profile.use_tls,
        .allow_insecure_plaintext = s->allow_plaintext,
        .ca_pem = proven_mem_view_from_owned(ca_pem),
        .tls_hostname = proven_u8str_view_from_cstr(s->profile.host),
        .diag = &diag,
        .auth_mode = s->auth_mode,
        .allow_insecure_sasl_plain = false,
        .sasl_provider = rs_win_sasl_provider(),
    };

    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    proven_err_t err = rs_spice_channel_connect(s->alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        rs_main_cleanup_creds(s, &ca_pem);
        char dmsg[384];
        rs_spice_format_diag(&diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        return 0u;
    }
    InterlockedExchange(&s->main_up, 1);

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Connected to %s:%u (auth=%s ssf=%u, mini_header=%u, common_caps=0x%x)",
        s->profile.host,
        (unsigned)s->profile.port,
        (s->main_ch.auth_mech[0] != '\0') ? s->main_ch.auth_mech : "SPICE",
        (unsigned)s->main_ch.auth_ssf,
        s->main_ch.mini_header ? 1u : 0u,
        (unsigned)s->main_ch.common_caps);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        rs_main_cleanup_creds(s, &ca_pem);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_main_init_t minit = { 0 };
    bool got_init = false;
    uint16_t init_last_type = 0u;
    uint32_t init_last_size = 0u;
    proven_err_t init_err = PROVEN_OK;
    proven_net_deadline_t dl = proven_net_deadline_in(5000u);
    rs_main_init_wait_ctx_t init_wait = {
        .s = s,
        .dl = dl,
        .minit = &minit,
        .got_init = &got_init,
        .last_type = &init_last_type,
        .last_size = &init_last_size,
    };
    for (int step = 0; step < 16 && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_read_msg(&s->main_ch, s->alloc, dl, &hdr, &body);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        init_last_type = hdr.type;
        init_last_size = hdr.size;
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->main_ch, &hdr, proven_mem_view_from_owned(body), dl, &handled);
        if (proven_is_ok(err) && !handled) {
            if (hdr.type == RS_SPICE_MSG_LIST) {
                err = rs_spice_dispatch_msg_list(
                    proven_mem_view_from_owned(body), rs_main_init_sub_cb, &init_wait);
            } else if (hdr.type == RS_SPICE_MSG_MAIN_INIT) {
                err = rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit);
                got_init = proven_is_ok(err);
            }
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        if (got_init) break;
    }

    if (!got_init || minit.session_id == 0u) {
        rs_main_cleanup_creds(s, &ca_pem);
        char emsg[384];
        if (!proven_is_ok(init_err)) {
            snprintf(emsg, sizeof(emsg),
                     "[Main] Failed waiting for MAIN_INIT (last=%s msg=%u size=%u): %s [%s]",
                     rs_spice_msg_name(RS_SPICE_CH_MAIN, init_last_type),
                     (unsigned)init_last_type,
                     (unsigned)init_last_size,
                     proven_err_message(init_err),
                     proven_err_name(init_err));
        } else {
            snprintf(emsg, sizeof(emsg),
                     "[Main] Handshake missing MAIN_INIT (session_id=0x%x, last=%s msg=%u)",
                     (unsigned)minit.session_id,
                     rs_spice_msg_name(RS_SPICE_CH_MAIN, init_last_type),
                     (unsigned)init_last_type);
        }
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    EnterCriticalSection(&s->state_lock);
    s->session_id = minit.session_id;
    LeaveCriticalSection(&s->state_lock);
    s->display_channels_hint = minit.display_channels_hint;

    if (minit.agent_connected != 0u) {
        EnterCriticalSection(&s->agent_lock);
        s->agent_connected = true;
        s->agent_started = false;
        s->agent_server_tokens = minit.agent_tokens;
        LeaveCriticalSection(&s->agent_lock);
    }

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Initialized (session_id=0x%x, mouse_mode=%u, agent=%u, tokens=%u)",
        (unsigned)minit.session_id,
        (unsigned)minit.current_mouse_mode,
        (unsigned)minit.agent_connected,
        (unsigned)minit.agent_tokens);

    dl = proven_net_deadline_in(5000u);
    InterlockedExchange(&s->abs_mouse, (minit.current_mouse_mode == 2u) ? 1 : 0);
    if (minit.current_mouse_mode != 2u && (minit.supported_mouse_modes & 2u) != 0u) {
        uint8_t mm_req[4];
        rs_put_u32_le(mm_req, 2u);
        proven_err_t mm_err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
            (proven_mem_view_t){ .ptr = mm_req, .size = 4u }, dl);
        if (!proven_is_ok(mm_err)) {
            rs_win_log_appendf_utf8("WARN", "[Main] MOUSE_MODE_REQUEST failed: %s [%s]",
                                    proven_err_message(mm_err), proven_err_name(mm_err));
        }
    }
    proven_err_t att_err = rs_spice_main_send_attach_channels(&s->main_ch, dl);
    if (!proven_is_ok(att_err)) {
        rs_main_cleanup_creds(s, &ca_pem);
        char emsg[384];
        snprintf(emsg, sizeof(emsg), "[Main] Failed to send ATTACH_CHANNELS: %s [%s]",
                 proven_err_message(att_err), proven_err_name(att_err));
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    uint8_t extra_disp_ids[RS_WIN_MAX_MONITORS - 1u] = { 0 };
    size_t extra_id_count = 0u;
    uint8_t usb_ids[RS_WIN_MAX_USB_SLOTS] = { 0 };
    size_t usb_id_count = 0u;
    bool have_channels_list = false;
    rs_win_ch_ctx_t pre_ctx = { .s = s };
    for (int poll_i = 0; poll_i < 4 && !have_channels_list; ++poll_i) {
        rs_spice_msg_hdr_t ch_hdr;
        proven_mem_t ch_body;
        proven_err_t ch_err = rs_spice_channel_poll_msg(
            &s->main_ch, s->alloc, 30u, 3000u, &ch_hdr, &ch_body);
        if (ch_err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(ch_err)) break;
        if (ch_hdr.type == RS_SPICE_MSG_MAIN_CHANNELS_LIST) {
            rs_spice_channel_id_t clist[64];
            size_t clist_n = 0u;
            if (proven_is_ok(rs_spice_parse_channels_list(
                    proven_mem_view_from_owned(ch_body), clist, 64u, &clist_n))) {
                have_channels_list = true;
                for (size_t ci = 0u; ci < clist_n; ++ci) {
                    if (clist[ci].type == RS_SPICE_CH_DISPLAY && clist[ci].id > 0u &&
                        extra_id_count < (RS_WIN_MAX_MONITORS - 1u)) {
                        bool dup = false;
                        for (size_t ei = 0u; ei < extra_id_count; ++ei) {
                            if (extra_disp_ids[ei] == clist[ci].id) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) extra_disp_ids[extra_id_count++] = clist[ci].id;
                    } else if (clist[ci].type == RS_SPICE_CH_USBREDIR &&
                               usb_id_count < RS_WIN_MAX_USB_SLOTS) {
                        bool dup = false;
                        for (size_t ui = 0u; ui < usb_id_count; ++ui) {
                            if (usb_ids[ui] == clist[ci].id) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) usb_ids[usb_id_count++] = clist[ci].id;
                    }
                }
            }
        } else {
            (void)rs_main_dispatch_one(&pre_ctx, ch_hdr.type, proven_mem_view_from_owned(ch_body));
        }
        if (ch_body.size > 0u) s->alloc.free_fn(s->alloc.ctx, ch_body.ptr);
    }
    for (size_t i = 0u; i + 1u < extra_id_count; ++i) {
        for (size_t j = i + 1u; j < extra_id_count; ++j) {
            if (extra_disp_ids[j] < extra_disp_ids[i]) {
                uint8_t tmp = extra_disp_ids[i];
                extra_disp_ids[i] = extra_disp_ids[j];
                extra_disp_ids[j] = tmp;
            }
        }
    }
    if (!have_channels_list && s->display_channels_hint > 1u) {
        uint32_t max_h = s->display_channels_hint;
        if (max_h > RS_WIN_MAX_MONITORS) max_h = RS_WIN_MAX_MONITORS;
        for (uint32_t id = 1u; id < max_h && extra_id_count < (RS_WIN_MAX_MONITORS - 1u); ++id) {
            extra_disp_ids[extra_id_count++] = (uint8_t)id;
        }
    }

    rs_spice_diag_t disp_diag = { 0 };
    rs_spice_connect_options_t disp_opt = opt;
    disp_opt.connection_id = minit.session_id;
    disp_opt.channel_type = RS_SPICE_CH_DISPLAY;
    disp_opt.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION) |
                            (1u << RS_SPICE_DISPLAY_CAP_MONITORS_CONFIG);
    disp_opt.diag = &disp_diag;
    err = rs_spice_channel_connect(s->alloc, &disp_opt, &s->disp_ch, &lerr);
    if (!proven_is_ok(err)) {
        rs_main_cleanup_creds(s, &ca_pem);
        char dmsg[384];
        rs_spice_format_diag(&disp_diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }
    InterlockedExchange(&s->disp_up, 1);
    rs_win_log_appendf_utf8("INFO", "[Display] Connected (channel_caps=0x%x)",
                            (unsigned)s->disp_ch.channel_caps);

    uint32_t ex_n = 0u;
    for (size_t ei = 0u;
         ei < extra_id_count && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0;
         ++ei) {
        rs_spice_diag_t ex_diag = { 0 };
        rs_spice_connect_options_t ex_opt = disp_opt;
        ex_opt.channel_id = extra_disp_ids[ei];
        ex_opt.diag = &ex_diag;
        rs_spice_link_err_t ex_lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_win_extra_disp_t *ed = &s->extra_disp[ex_n];
        if (proven_is_ok(rs_spice_channel_connect(s->alloc, &ex_opt, &ed->ch, &ex_lerr))) {
            ed->parent = s;
            ed->channel_id = extra_disp_ids[ei];
            ed->connected = true;
            InterlockedExchange(&ed->up, 1);
            rs_win_log_appendf_utf8("INFO", "[Display#%u] Connected", (unsigned)ed->channel_id);
            ++ex_n;
        } else if (ex_lerr != RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            char wmsg[384];
            rs_spice_format_diag(&ex_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("WARN", wmsg);
        }
    }
    EnterCriticalSection(&s->display_lock);
    s->extra_disp_count = ex_n;
    LeaveCriticalSection(&s->display_lock);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        rs_main_cleanup_creds(s, &ca_pem);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_diag_t cur_diag = { 0 };
    rs_spice_connect_options_t cur_opt = opt;
    cur_opt.connection_id = minit.session_id;
    cur_opt.channel_type = RS_SPICE_CH_CURSOR;
    cur_opt.channel_caps = 0u;
    cur_opt.diag = &cur_diag;
    s->has_cur = proven_is_ok(rs_spice_channel_connect(s->alloc, &cur_opt, &s->cur_ch, &lerr));
    if (s->has_cur) {
        InterlockedExchange(&s->cur_up, 1);
        rs_win_log_append_utf8("INFO", "[Cursor] Connected");
    } else {
        char wmsg[384];
        rs_spice_format_diag(&cur_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
        rs_win_log_append_utf8("WARN", wmsg);
    }

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t inp_diag = { 0 };
        rs_spice_connect_options_t inp_opt = opt;
        inp_opt.connection_id = minit.session_id;
        inp_opt.channel_type = RS_SPICE_CH_INPUTS;
        inp_opt.channel_caps = 0u;
        inp_opt.diag = &inp_diag;
        s->has_inp = proven_is_ok(rs_spice_channel_connect(s->alloc, &inp_opt, &s->inp_ch, &lerr));
        if (s->has_inp) {
            InterlockedExchange(&s->inp_up, 1);
            rs_win_log_append_utf8("INFO", "[Inputs] Connected");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&inp_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("WARN", wmsg);
        }
    }

    bool pb_en = false, rec_en = false, wd_en = false, sc_en = false;
    bool wd_ro = true;
    char wd_dir[RS_PROFILE_CA_CAP] = { 0 };
    EnterCriticalSection(&s->agent_lock);
    pb_en = s->settings.audio_playback_enabled;
    rec_en = s->settings.audio_record_enabled;
    wd_en = s->settings.webdav_enabled;
    wd_ro = s->settings.webdav_readonly;
    snprintf(wd_dir, sizeof(wd_dir), "%s", s->settings.webdav_share_dir);
    sc_en = s->settings.smartcard_enabled;
    LeaveCriticalSection(&s->agent_lock);

    if (pb_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->pb_opus_cap = rs_win_audio_probe_opus_decoder();
        rs_spice_diag_t pb_diag = { 0 };
        rs_spice_connect_options_t pb_opt = opt;
        pb_opt.connection_id = minit.session_id;
        pb_opt.channel_type = RS_SPICE_CH_PLAYBACK;
        pb_opt.channel_caps = (1u << RS_SPICE_PLAYBACK_CAP_VOLUME) |
                              (1u << RS_SPICE_PLAYBACK_CAP_LATENCY) |
                              (s->pb_opus_cap ? (1u << RS_SPICE_PLAYBACK_CAP_OPUS) : 0u);
        pb_opt.diag = &pb_diag;
        rs_spice_link_err_t pb_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_pb = proven_is_ok(rs_spice_channel_connect(s->alloc, &pb_opt, &s->pb_ch, &pb_lerr));
        if (s->has_pb) {
            InterlockedExchange(&s->pb_up, 1);
            rs_win_log_appendf_utf8(
                "INFO", "[Playback] Connected (opus_cap=%s)", s->pb_opus_cap ? "on" : "off");
        } else if (pb_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Playback] Server has no audio playback device");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&pb_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (rec_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->rec_opus_cap = rs_win_audio_probe_opus_encoder();
        rs_spice_diag_t rec_diag = { 0 };
        rs_spice_connect_options_t rec_opt = opt;
        rec_opt.connection_id = minit.session_id;
        rec_opt.channel_type = RS_SPICE_CH_RECORD;
        rec_opt.channel_caps = (1u << RS_SPICE_RECORD_CAP_VOLUME) |
                               (s->rec_opus_cap ? (1u << RS_SPICE_RECORD_CAP_OPUS) : 0u);
        rec_opt.diag = &rec_diag;
        rs_spice_link_err_t rec_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_rec = proven_is_ok(rs_spice_channel_connect(s->alloc, &rec_opt, &s->rec_ch, &rec_lerr));
        if (s->has_rec) {
            InterlockedExchange(&s->rec_up, 1);
            rs_win_log_appendf_utf8(
                "INFO", "[Record] Connected (opus_cap=%s)", s->rec_opus_cap ? "on" : "off");
        } else if (rec_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Record] Server has no microphone capture device");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&rec_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (wd_en && wd_dir[0] != '\0' && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t wd_diag = { 0 };
        rs_spice_connect_options_t wd_opt = opt;
        wd_opt.connection_id = minit.session_id;
        wd_opt.channel_type = RS_SPICE_CH_WEBDAV;
        wd_opt.channel_caps = 0u;
        wd_opt.diag = &wd_diag;
        rs_spice_link_err_t wd_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_webdav = proven_is_ok(rs_spice_channel_connect(s->alloc, &wd_opt, &s->webdav_ch, &wd_lerr));
        if (s->has_webdav) {
            InterlockedExchange(&s->webdav_up, 1);
            rs_win_log_appendf_utf8("INFO", "[WebDAV] Connected (ro=%s, dir=%s)",
                                    wd_ro ? "on" : "off", wd_dir);
        } else if (wd_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[WebDAV] Server has no org.spice-space.webdav.0 channel");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&wd_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (sc_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t sc_diag = { 0 };
        rs_spice_connect_options_t sc_opt = opt;
        sc_opt.connection_id = minit.session_id;
        sc_opt.channel_type = RS_SPICE_CH_SMARTCARD;
        sc_opt.channel_caps = 0u;
        sc_opt.diag = &sc_diag;
        rs_spice_link_err_t sc_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_scard = proven_is_ok(rs_spice_channel_connect(s->alloc, &sc_opt, &s->scard_ch, &sc_lerr));
        if (s->has_scard) {
            InterlockedExchange(&s->scard_up, 1);
            rs_win_log_append_utf8("INFO", "[Smartcard] Connected");
        } else if (sc_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Smartcard] Server has no smartcard channel");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&sc_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    uint32_t usb_n = 0u;
    for (size_t ui = 0u;
         ui < usb_id_count && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0;
         ++ui) {
        rs_spice_diag_t u_diag = { 0 };
        rs_spice_connect_options_t u_opt = opt;
        u_opt.connection_id = minit.session_id;
        u_opt.channel_type = RS_SPICE_CH_USBREDIR;
        u_opt.channel_id = usb_ids[ui];
        u_opt.channel_caps = 0u;
        u_opt.diag = &u_diag;
        rs_spice_link_err_t u_lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_win_usb_slot_t *us = &s->usb_slots[usb_n];
        if (proven_is_ok(rs_spice_channel_connect(s->alloc, &u_opt, &us->ch, &u_lerr))) {
            us->parent = s;
            us->channel_id = usb_ids[ui];
            us->connected = true;
            InterlockedExchange(&us->up, 1);
            ++usb_n;
        }
    }
    s->usb_slot_count = usb_n;
    if (usb_n > 0u) {
        rs_win_log_appendf_utf8("INFO", "[USBRedir] Connected %u channel(s)", (unsigned)usb_n);
    }

    rs_main_cleanup_creds(s, &ca_pem);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->disp_th = CreateThread(nullptr, 0u, rs_disp_thread_fn, s, 0u, nullptr);
        if (s->disp_th == nullptr) {
            InterlockedExchange(&s->disp_up, 0);
            for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
                InterlockedExchange(&s->extra_disp[ek].up, 0);
            }
            InterlockedExchange(&s->cur_up, 0);
            InterlockedExchange(&s->inp_up, 0);
            InterlockedExchange(&s->pb_up, 0);
            InterlockedExchange(&s->rec_up, 0);
            InterlockedExchange(&s->webdav_up, 0);
            InterlockedExchange(&s->scard_up, 0);
            InterlockedExchange(&s->stop_req, 1);
            rs_sess_set_status(s, RS_SESS_ERROR, L"Failed to start display worker thread");
        } else {
            for (uint32_t ek = 0u; ek < s->extra_disp_count; ++ek) {
                if (s->extra_disp[ek].connected) {
                    s->extra_disp[ek].th = CreateThread(
                        nullptr, 0u, rs_extra_disp_thread_fn, &s->extra_disp[ek], 0u, nullptr);
                    if (s->extra_disp[ek].th == nullptr) {
                        InterlockedExchange(&s->extra_disp[ek].up, 0);
                    }
                }
            }
            if (s->has_cur) {
                s->cur_th = CreateThread(nullptr, 0u, rs_cursor_thread_fn, s, 0u, nullptr);
                if (s->cur_th == nullptr) InterlockedExchange(&s->cur_up, 0);
            }
            if (s->has_inp) {
                s->inp_th = CreateThread(nullptr, 0u, rs_inp_thread_fn, s, 0u, nullptr);
                if (s->inp_th == nullptr) InterlockedExchange(&s->inp_up, 0);
            }
            if (s->has_pb) {
                s->pb_th = CreateThread(nullptr, 0u, rs_pb_thread_fn, s, 0u, nullptr);
                if (s->pb_th == nullptr) InterlockedExchange(&s->pb_up, 0);
            }
            if (s->has_rec) {
                s->rec_th = CreateThread(nullptr, 0u, rs_rec_thread_fn, s, 0u, nullptr);
                if (s->rec_th == nullptr) InterlockedExchange(&s->rec_up, 0);
            }
            if (s->has_webdav) {
                s->webdav_th = CreateThread(nullptr, 0u, rs_webdav_thread_fn, s, 0u, nullptr);
                if (s->webdav_th == nullptr) InterlockedExchange(&s->webdav_up, 0);
            }
            if (s->has_scard) {
                s->scard_th = CreateThread(nullptr, 0u, rs_scard_thread_fn, s, 0u, nullptr);
                if (s->scard_th == nullptr) InterlockedExchange(&s->scard_up, 0);
            }
            for (uint32_t uk = 0u; uk < s->usb_slot_count; ++uk) {
                if (s->usb_slots[uk].connected) {
                    s->usb_slots[uk].th = CreateThread(
                        nullptr, 0u, rs_usb_slot_thread_fn, &s->usb_slots[uk], 0u, nullptr);
                    if (s->usb_slots[uk].th == nullptr) {
                        InterlockedExchange(&s->usb_slots[uk].up, 0);
                    }
                }
            }
            rs_sess_set_status(s, RS_SESS_CONNECTED, L"Connected");
        }
    } else {
        InterlockedExchange(&s->disp_up, 0);
        for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
            InterlockedExchange(&s->extra_disp[ek].up, 0);
        }
        InterlockedExchange(&s->cur_up, 0);
        InterlockedExchange(&s->inp_up, 0);
        InterlockedExchange(&s->pb_up, 0);
        InterlockedExchange(&s->rec_up, 0);
        InterlockedExchange(&s->webdav_up, 0);
        InterlockedExchange(&s->scard_up, 0);
        for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
            InterlockedExchange(&s->usb_slots[uk].up, 0);
        }
    }

    bool server_error = false;
    proven_err_t main_err = PROVEN_OK;
    const char *main_stage = "recv";
    uint16_t main_msg_type = 0u;
    uint32_t main_msg_size = 0u;
    rs_win_ch_ctx_t main_ctx = { .s = s };
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        err = rs_main_service_agent_tx(s);
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "send";
            break;
        }

        EnterCriticalSection(&s->agent_lock);
        bool fast_poll = (s->tx_count > 0u ||
                          (s->up.active && !s->up.waiting_start_ack) ||
                          (s->dn_prompt_pending && s->dn_prompt_decided));
        LeaveCriticalSection(&s->agent_lock);

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_poll_msg(
            &s->main_ch, s->alloc, fast_poll ? 5u : 25u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "recv";
            break;
        }
        err = rs_main_dispatch_one(&main_ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "handle";
            main_msg_type = hdr.type;
            main_msg_size = hdr.size;
            break;
        }
    }

    if (server_error && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "ERROR",
            "[Main] %s error on %s (msg=%u, size=%u): %s [%s]",
            main_stage,
            rs_spice_msg_name(RS_SPICE_CH_MAIN, main_msg_type),
            (unsigned)main_msg_type,
            (unsigned)main_msg_size,
            proven_err_message(main_err),
            proven_err_name(main_err));
    }

    InterlockedExchange(&s->stop_req, 1);
    InterlockedExchange(&s->main_up, 0);
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->disp_th != nullptr) { WaitForSingleObject(s->disp_th, INFINITE); CloseHandle(s->disp_th); s->disp_th = nullptr; }
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (s->extra_disp[ek].th != nullptr) {
            WaitForSingleObject(s->extra_disp[ek].th, INFINITE);
            CloseHandle(s->extra_disp[ek].th);
            s->extra_disp[ek].th = nullptr;
        }
    }
    if (s->cur_th != nullptr) { WaitForSingleObject(s->cur_th, INFINITE); CloseHandle(s->cur_th); s->cur_th = nullptr; }
    if (s->inp_th != nullptr) { WaitForSingleObject(s->inp_th, INFINITE); CloseHandle(s->inp_th); s->inp_th = nullptr; }
    if (s->pb_th != nullptr) { WaitForSingleObject(s->pb_th, INFINITE); CloseHandle(s->pb_th); s->pb_th = nullptr; }
    if (s->rec_th != nullptr) { WaitForSingleObject(s->rec_th, INFINITE); CloseHandle(s->rec_th); s->rec_th = nullptr; }
    if (s->webdav_th != nullptr) { WaitForSingleObject(s->webdav_th, INFINITE); CloseHandle(s->webdav_th); s->webdav_th = nullptr; }
    if (s->scard_th != nullptr) { WaitForSingleObject(s->scard_th, INFINITE); CloseHandle(s->scard_th); s->scard_th = nullptr; }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (s->usb_slots[uk].th != nullptr) {
            WaitForSingleObject(s->usb_slots[uk].th, INFINITE);
            CloseHandle(s->usb_slots[uk].th);
            s->usb_slots[uk].th = nullptr;
        }
    }

    EnterCriticalSection(&s->state_lock);
    bool keep_err = (s->phase == RS_SESS_ERROR);
    LeaveCriticalSection(&s->state_lock);
    if (!keep_err) {
        if (!server_error) {
            rs_win_log_appendf_utf8("INFO", "Session closed (%s:%u)",
                                    s->profile.host, (unsigned)s->profile.port);
        }
        rs_sess_set_status(
            s, RS_SESS_DISCONNECTED, server_error ? L"Disconnected" : L"Closed");
    }
    return 0u;
}

proven_err_t rs_win_session_start(
    HWND notify_hwnd,
    const rs_profile_t *profile,
    proven_u8str_view_t username_utf8,
    proven_u8str_view_t password_utf8,
    rs_spice_auth_mode_t auth_mode,
    bool allow_insecure_plaintext,
    const rs_global_settings_t *settings,
    rs_win_session_t **out_sess) {
    if (profile == nullptr || out_sess == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_sess = nullptr;
    if (username_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_username) ||
        password_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_password)) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_session_t), 16u);
    if (!proven_is_ok(mem.err)) return mem.err;

    rs_win_session_t *s = (rs_win_session_t *)mem.value.ptr;
    memset(s, 0, sizeof(*s));
    s->alloc = alloc;
    s->notify_hwnd = notify_hwnd;
    s->profile = *profile;
    s->allow_plaintext = allow_insecure_plaintext;
    s->auth_mode = auth_mode;
    if (username_utf8.size > 0u && username_utf8.ptr != nullptr) {
        memcpy(s->temp_username, username_utf8.ptr, username_utf8.size);
    }
    s->temp_username[username_utf8.size] = '\0';
    if (password_utf8.size > 0u && password_utf8.ptr != nullptr) {
        memcpy(s->temp_password, password_utf8.ptr, password_utf8.size);
    }
    s->temp_password[password_utf8.size] = '\0';
    s->phase = RS_SESS_CONNECTING;
    wcsncpy(s->status_msg, L"Connecting...", 127u);
    s->start_tick_ms = GetTickCount64();
    s->up.hf = INVALID_HANDLE_VALUE;
    s->dn.hf = INVALID_HANDLE_VALUE;

    if (settings != nullptr) {
        s->settings = *settings;
        rs_settings_normalize(&s->settings);
    } else {
        rs_settings_defaults(&s->settings);
    }

    proven_result_mem_mut_t tx_mem = alloc.alloc_fn(
        alloc.ctx, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP, 16u);
    if (!proven_is_ok(tx_mem.err)) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        alloc.free_fn(alloc.ctx, s);
        return tx_mem.err;
    }
    memset(tx_mem.value.ptr, 0, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP);
    s->tx_q = (rs_agent_chunk_node_t *)tx_mem.value.ptr;

    InitializeCriticalSection(&s->state_lock);
    InitializeCriticalSection(&s->display_lock);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        s->extra_disp[ek].parent = s;
        InitializeCriticalSection(&s->extra_disp[ek].lock);
        rs_display_init(&s->extra_disp[ek].disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        s->usb_slots[uk].parent = s;
        InitializeCriticalSection(&s->usb_slots[uk].lock);
    }
    InitializeCriticalSection(&s->cursor_lock);
    InitializeCriticalSection(&s->input_lock);
    InitializeCriticalSection(&s->agent_lock);
    InitializeCriticalSection(&s->audio_lock);
    s->input_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (s->input_event == nullptr) {
        for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
            DeleteCriticalSection(&s->usb_slots[uk].lock);
        }
        for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
            rs_display_destroy(&s->extra_disp[ek].disp);
            DeleteCriticalSection(&s->extra_disp[ek].lock);
        }
        DeleteCriticalSection(&s->audio_lock);
        DeleteCriticalSection(&s->agent_lock);
        DeleteCriticalSection(&s->input_lock);
        DeleteCriticalSection(&s->cursor_lock);
        DeleteCriticalSection(&s->display_lock);
        DeleteCriticalSection(&s->state_lock);
        alloc.free_fn(alloc.ctx, s->tx_q);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        alloc.free_fn(alloc.ctx, s);
        return PROVEN_ERR_NOMEM;
    }

    rs_display_init(&s->disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    rs_cursor_init(&s->cursor, alloc);
    rs_vdagent_rx_init(&s->agent_rx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);
    rs_audio_playback_init(&s->pb_st);
    rs_audio_record_init(&s->rec_st);

    s->main_th = CreateThread(nullptr, 0u, rs_main_thread_fn, s, 0u, nullptr);
    if (s->main_th == nullptr) {
        rs_win_session_stop(s);
        return PROVEN_ERR_INVALID_STATE;
    }

    *out_sess = s;
    return PROVEN_OK;
}

void rs_win_session_stop(rs_win_session_t *s) {
    if (s == nullptr) return;
    InterlockedExchange(&s->stop_req, 1);
    EnterCriticalSection(&s->state_lock);
    s->notify_hwnd = nullptr;
    LeaveCriticalSection(&s->state_lock);
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->main_th != nullptr) {
        WaitForSingleObject(s->main_th, INFINITE);
        CloseHandle(s->main_th);
        s->main_th = nullptr;
    }

    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (s->usb_slots[uk].connected) {
            rs_spice_channel_close(&s->usb_slots[uk].ch);
        }
    }
    rs_spice_channel_close(&s->scard_ch);
    rs_spice_channel_close(&s->webdav_ch);
    rs_spice_channel_close(&s->rec_ch);
    rs_spice_channel_close(&s->pb_ch);
    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->cur_ch);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (s->extra_disp[ek].connected) {
            rs_spice_channel_close(&s->extra_disp[ek].ch);
        }
    }
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);

    EnterCriticalSection(&s->agent_lock);
    rs_close_upload_locked(s, "Stopped");
    rs_close_download_locked(s, true, "Stopped");
    if (s->tx_q != nullptr) {
        for (size_t i = 0u; i < s->tx_count; ++i) {
            size_t idx = (s->tx_head + i) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[idx].bytes != nullptr) {
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[idx].bytes);
            }
        }
        s->alloc.free_fn(s->alloc.ctx, s->tx_q);
        s->tx_q = nullptr;
    }
    if (s->host_clip_utf8 != nullptr) {
        s->alloc.free_fn(s->alloc.ctx, s->host_clip_utf8);
        s->host_clip_utf8 = nullptr;
    }
    if (s->guest_clip_utf8 != nullptr) {
        s->alloc.free_fn(s->alloc.ctx, s->guest_clip_utf8);
        s->guest_clip_utf8 = nullptr;
    }
    rs_vdagent_rx_destroy(&s->agent_rx);
    LeaveCriticalSection(&s->agent_lock);

    rs_cursor_destroy(&s->cursor);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        rs_display_destroy(&s->extra_disp[ek].disp);
        DeleteCriticalSection(&s->extra_disp[ek].lock);
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        DeleteCriticalSection(&s->usb_slots[uk].lock);
    }
    rs_display_destroy(&s->disp);
    if (s->input_event != nullptr) CloseHandle(s->input_event);
    DeleteCriticalSection(&s->audio_lock);
    DeleteCriticalSection(&s->agent_lock);
    DeleteCriticalSection(&s->input_lock);
    DeleteCriticalSection(&s->cursor_lock);
    DeleteCriticalSection(&s->display_lock);
    DeleteCriticalSection(&s->state_lock);

    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    proven_allocator_t alloc = s->alloc;
    alloc.free_fn(alloc.ctx, s);
}

void rs_win_session_update_settings(rs_win_session_t *s, const rs_global_settings_t *settings) {
    if (s == nullptr || settings == nullptr) return;
    EnterCriticalSection(&s->agent_lock);
    bool xfer_changed = (s->settings.file_xfer_enabled != settings->file_xfer_enabled);
    bool force_changed = (s->settings.force_resolution != settings->force_resolution) ||
                         (s->settings.forced_width != settings->forced_width) ||
                         (s->settings.forced_height != settings->forced_height);
    s->settings = *settings;
    rs_settings_normalize(&s->settings);
    if (s->agent_connected && xfer_changed) {
        rs_agent_queue_caps_locked(s, false);
    }
    if (s->agent_connected && force_changed && s->settings.force_resolution) {
        s->last_forced_w = s->settings.forced_width;
        s->last_forced_h = s->settings.forced_height;
        s->forced_attempts = 1u;
        s->last_forced_ms = GetTickCount64();
        rs_agent_queue_mon_cfg_locked(s, s->settings.forced_width, s->settings.forced_height);
    }
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_free_buf(rs_win_session_t *s, void *ptr) {
    if (s == nullptr || ptr == nullptr) return;
    s->alloc.free_fn(s->alloc.ctx, ptr);
}

void rs_win_session_enqueue_input(rs_win_session_t *s, const rs_win_input_cmd_t *cmd) {
    if (s == nullptr || cmd == nullptr) return;
    EnterCriticalSection(&s->input_lock);
    if (cmd->kind == RS_INP_CMD_MOUSE_POS && s->inp_count > 0u) {
        size_t tail = (s->inp_head + s->inp_count - 1u) % RS_WIN_INP_Q_CAP;
        if (s->inp_q[tail].kind == RS_INP_CMD_MOUSE_POS) {
            s->inp_q[tail] = *cmd;
            LeaveCriticalSection(&s->input_lock);
            SetEvent(s->input_event);
            return;
        }
    }
    if (s->inp_count < RS_WIN_INP_Q_CAP) {
        size_t tail = (s->inp_head + s->inp_count) % RS_WIN_INP_Q_CAP;
        s->inp_q[tail] = *cmd;
        ++s->inp_count;
    } else if (cmd->kind == RS_INP_CMD_RELEASE_ALL) {
        s->inp_head = 0u;
        s->inp_count = 1u;
        s->inp_q[0] = *cmd;
    }
    LeaveCriticalSection(&s->input_lock);
    if (s->input_event != nullptr) SetEvent(s->input_event);
}

bool rs_win_session_get_surface_size(rs_win_session_t *s, uint32_t *out_w, uint32_t *out_h) {
    if (s == nullptr || out_w == nullptr || out_h == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    bool ok = false;
    if (s->extra_disp_count == 0u && s->disp.head_count > 0u &&
        s->disp.heads[0].active && s->disp.heads[0].width > 0u && s->disp.heads[0].height > 0u) {
        *out_w = s->disp.heads[0].width;
        *out_h = s->disp.heads[0].height;
        ok = true;
    } else {
        const rs_surface_t *prim = rs_display_primary(&s->disp);
        ok = (prim != nullptr && prim->width > 0u && prim->height > 0u);
        if (ok) {
            *out_w = prim->width;
            *out_h = prim->height;
        }
    }
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

bool rs_win_session_has_frame(rs_win_session_t *s) {
    if (s == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    bool ok = (prim != nullptr && prim->pixels != nullptr &&
               prim->width > 0u && prim->height > 0u &&
               (s->disp.marked ||
                s->disp.stats.draw_copy > 0u ||
                s->disp.stats.draw_fill > 0u ||
                s->disp.stats.copy_bits > 0u ||
                s->disp.stats.stream_frames > 0u));
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

rs_win_session_phase_t rs_win_session_get_status(
    rs_win_session_t *s,
    wchar_t *out_msg,
    size_t msg_cap) {
    if (s == nullptr) return RS_SESS_DISCONNECTED;
    EnterCriticalSection(&s->state_lock);
    rs_win_session_phase_t ph = s->phase;
    if (out_msg != nullptr && msg_cap > 0u) {
        wcsncpy(out_msg, s->status_msg, msg_cap - 1u);
        out_msg[msg_cap - 1u] = L'\0';
    }
    LeaveCriticalSection(&s->state_lock);
    return ph;
}

void rs_win_session_get_info(rs_win_session_t *s, rs_win_session_info_t *out) {
    if (out == nullptr) return;
    memset(out, 0, sizeof(*out));
    if (s == nullptr) return;

    snprintf(out->host, sizeof(out->host), "%s", s->profile.host);
    out->port = s->profile.port;
    out->use_tls = s->profile.use_tls;
    out->abs_mouse = (InterlockedCompareExchange(&s->abs_mouse, 0, 0) != 0);
    out->uptime_ms = GetTickCount64() - s->start_tick_ms;

    EnterCriticalSection(&s->state_lock);
    out->phase = s->phase;
    out->session_id = s->session_id;
    LeaveCriticalSection(&s->state_lock);

    out->main_connected = (InterlockedCompareExchange(&s->main_up, 0, 0) != 0);
    out->disp_connected = (InterlockedCompareExchange(&s->disp_up, 0, 0) != 0);
    out->cur_connected  = (InterlockedCompareExchange(&s->cur_up, 0, 0) != 0);
    out->inp_connected  = (InterlockedCompareExchange(&s->inp_up, 0, 0) != 0);
    out->pb_connected     = (InterlockedCompareExchange(&s->pb_up, 0, 0) != 0);
    out->rec_connected    = (InterlockedCompareExchange(&s->rec_up, 0, 0) != 0);
    out->webdav_connected = (InterlockedCompareExchange(&s->webdav_up, 0, 0) != 0);
    out->scard_connected  = (InterlockedCompareExchange(&s->scard_up, 0, 0) != 0);
    out->webdav_reqs      = (uint32_t)InterlockedCompareExchange(&s->webdav_reqs, 0, 0);
    out->scard_readers    = (uint32_t)InterlockedCompareExchange(&s->scard_readers, 0, 0);
    out->usb_slot_count   = s->usb_slot_count;

    uint64_t rmsg = 0u, tmsg = 0u;
    if (out->main_connected) {
        memcpy(out->auth_mech, s->main_ch.auth_mech, sizeof(out->auth_mech));
        out->auth_mech[sizeof(out->auth_mech) - 1u] = '\0';
        out->auth_ssf = s->main_ch.auth_ssf;
        rs_spice_channel_get_stats(&s->main_ch, &out->main_rx_bytes, &out->main_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->disp_connected) {
        rs_spice_channel_get_stats(&s->disp_ch, &out->disp_rx_bytes, &out->disp_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (InterlockedCompareExchange(&s->extra_disp[ek].up, 0, 0) != 0) {
            uint64_t erx = 0u, etx = 0u, ermsg = 0u, etmsg = 0u;
            rs_spice_channel_get_stats(&s->extra_disp[ek].ch, &erx, &etx, &ermsg, &etmsg);
            out->disp_rx_bytes += erx;
            out->disp_tx_bytes += etx;
            out->total_rx_msgs += ermsg;
            out->total_tx_msgs += etmsg;
        }
    }
    if (out->cur_connected) {
        rs_spice_channel_get_stats(&s->cur_ch, &out->cur_rx_bytes, &out->cur_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->inp_connected) {
        rs_spice_channel_get_stats(&s->inp_ch, &out->inp_rx_bytes, &out->inp_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->pb_connected) {
        rs_spice_channel_get_stats(&s->pb_ch, &out->pb_rx_bytes, &out->pb_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->rec_connected) {
        rs_spice_channel_get_stats(&s->rec_ch, &out->rec_rx_bytes, &out->rec_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->webdav_connected) {
        rs_spice_channel_get_stats(&s->webdav_ch, &out->webdav_rx_bytes, &out->webdav_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->scard_connected) {
        rs_spice_channel_get_stats(&s->scard_ch, &out->scard_rx_bytes, &out->scard_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (InterlockedCompareExchange(&s->usb_slots[uk].up, 0, 0) != 0) {
            uint64_t urx = 0u, utx = 0u, urmsg = 0u, utmsg = 0u;
            rs_spice_channel_get_stats(&s->usb_slots[uk].ch, &urx, &utx, &urmsg, &utmsg);
            out->usb_rx_bytes += urx;
            out->usb_tx_bytes += utx;
            out->total_rx_msgs += urmsg;
            out->total_tx_msgs += utmsg;
        }
        EnterCriticalSection(&s->usb_slots[uk].lock);
        if (s->usb_slots[uk].attached) ++out->usb_attached_count;
        LeaveCriticalSection(&s->usb_slots[uk].lock);
    }
    out->total_rx_bytes = out->main_rx_bytes + out->disp_rx_bytes + out->cur_rx_bytes +
                          out->inp_rx_bytes + out->pb_rx_bytes + out->rec_rx_bytes +
                          out->webdav_rx_bytes + out->scard_rx_bytes + out->usb_rx_bytes;
    out->total_tx_bytes = out->main_tx_bytes + out->disp_tx_bytes + out->cur_tx_bytes +
                          out->inp_tx_bytes + out->pb_tx_bytes + out->rec_tx_bytes +
                          out->webdav_tx_bytes + out->scard_tx_bytes + out->usb_tx_bytes;

    EnterCriticalSection(&s->audio_lock);
    out->pb_active = s->pb_st.started;
    out->pb_mode = s->pb_st.mode;
    out->pb_freq = s->pb_st.frequency;
    out->pb_channels = s->pb_st.channels;
    out->pb_muted = s->pb_st.muted;
    out->rec_active = s->rec_st.started;
    out->rec_mode = s->rec_st.mode;
    out->rec_freq = s->rec_st.frequency;
    out->rec_channels = s->rec_st.channels;
    out->rec_muted = s->rec_st.muted;
    LeaveCriticalSection(&s->audio_lock);

    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (prim != nullptr) {
        out->guest_w = prim->width;
        out->guest_h = prim->height;
    }
    uint32_t sc = 0u;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_SURFACES; ++i) {
        if (s->disp.surfaces[i].active) ++sc;
    }
    size_t ci = 0u;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
        if (s->disp.cache.entries[i].used) ++ci;
    }
    out->surface_count = sc;
    out->cache_items = ci;
    out->cache_bytes = s->disp.cache.total_bytes;
    out->cache_max_bytes = s->disp.cache.max_bytes;
    out->disp_stats = s->disp.stats;
    LeaveCriticalSection(&s->display_lock);

    out->monitor_count = rs_win_session_get_monitor_count(s, &out->max_monitors);

    EnterCriticalSection(&s->agent_lock);
    out->vdagent_connected = s->agent_connected;
    out->vdagent_peer_caps = s->agent_peer_caps;
    out->preferred_compression = (uint8_t)s->settings.preferred_compression;
    out->xfer = s->xfer_snap;
    LeaveCriticalSection(&s->agent_lock);
}

bool rs_win_session_is_abs_mouse(rs_win_session_t *s) {
    if (s == nullptr) return true;
    return InterlockedCompareExchange(&s->abs_mouse, 0, 0) != 0;
}

uint32_t rs_win_session_get_usb_slot_count(rs_win_session_t *s) {
    if (s == nullptr) return 0u;
    uint32_t up_cnt = 0u;
    for (uint32_t i = 0u; i < RS_WIN_MAX_USB_SLOTS; ++i) {
        if (InterlockedCompareExchange(&s->usb_slots[i].up, 0, 0) != 0) ++up_cnt;
    }
    return up_cnt;
}

bool rs_win_session_get_usb_slot_device(
    rs_win_session_t *s,
    uint32_t slot_idx,
    bool *out_attached,
    rs_win_usb_dev_t *out_dev) {
    if (s == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    bool att = s->usb_slots[slot_idx].attached;
    if (out_attached != nullptr) *out_attached = att;
    if (out_dev != nullptr) {
        if (att) *out_dev = s->usb_slots[slot_idx].dev;
        else memset(out_dev, 0, sizeof(*out_dev));
    }
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return InterlockedCompareExchange(&s->usb_slots[slot_idx].up, 0, 0) != 0;
}

bool rs_win_session_usb_attach(
    rs_win_session_t *s,
    uint32_t slot_idx,
    const rs_win_usb_dev_t *dev) {
    if (s == nullptr || dev == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    if (InterlockedCompareExchange(&s->usb_slots[slot_idx].up, 0, 0) == 0) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    s->usb_slots[slot_idx].pending_dev = *dev;
    s->usb_slots[slot_idx].cmd_attach = true;
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return true;
}

bool rs_win_session_usb_detach(rs_win_session_t *s, uint32_t slot_idx) {
    if (s == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    s->usb_slots[slot_idx].cmd_detach = true;
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return true;
}

#endif /* _WIN32 */
