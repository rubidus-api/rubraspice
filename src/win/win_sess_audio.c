/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_log.h"

#include "proven/error.h"

#include <objbase.h>

typedef struct {
    rs_win_session_t          *s;
    rs_win_audio_out_t         out;
    rs_audio_playback_state_t  st;
} rs_pb_ctx_t;

typedef struct {
    rs_win_session_t         *s;
    rs_win_audio_in_t         in;
    rs_audio_record_state_t   st;
    bool                      opus_ok;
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

static proven_err_t rs_pb_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_pb_ctx_t *ctx = (rs_pb_ctx_t *)vctx;
    return rs_audio_playback_handle_msg(&ctx->st, sub_type, sub_body, &k_pb_cbs, ctx);
}

DWORD WINAPI rs_pb_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_owned = SUCCEEDED(hr_com);

    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);   /* little work, but on time */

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
        err = rs_spice_channel_dispatch_msg(
            &s->pb_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(2000u), rs_pb_sub_cb, &ctx);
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

static proven_err_t rs_rec_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_rec_ctx_t *ctx = (rs_rec_ctx_t *)vctx;
    return rs_audio_record_handle_msg(&ctx->st, sub_type, sub_body, &k_rec_cbs, ctx);
}

DWORD WINAPI rs_rec_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_owned = SUCCEEDED(hr_com);

    /* H-32: Intersect local Opus encoder support with server's RECORD_CAP_OPUS */
    bool server_has_opus = ((s->rec_ch.channel_caps & (1u << RS_SPICE_RECORD_CAP_OPUS)) != 0u);
    rs_rec_ctx_t ctx = { .s = s, .opus_ok = (s->rec_opus_cap && server_has_opus) };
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
        err = rs_spice_channel_dispatch_msg(
            &s->rec_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(2000u), rs_rec_sub_cb, &ctx);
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

#endif /* _WIN32 */
