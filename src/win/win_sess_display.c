/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_codec.h"
#include "win_log.h"

#include "proven/error.h"

#include <stdio.h>

typedef struct {
    rs_win_session_t *s;
    uint32_t          last_w;
    uint32_t          last_h;
    uint32_t          last_heads_gen;
    const char       *err_stage;
    uint16_t          err_msg_type;
    uint8_t           err_img_type;
    uint32_t          err_msg_size;
} rs_disp_msg_ctx_t;

static bool rs_disp_is_recoverable_err(proven_err_t err) {
    return err == PROVEN_ERR_NOT_FOUND ||
           err == PROVEN_ERR_UNSUPPORTED ||
           err == PROVEN_ERR_INVALID_FORMAT ||
           err == PROVEN_ERR_OVERFLOW ||
           err == PROVEN_ERR_OUT_OF_BOUNDS;
}

static proven_err_t rs_disp_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_disp_msg_ctx_t *dctx = (rs_disp_msg_ctx_t *)vctx;
    rs_win_session_t *s = dctx->s;
    bool size_changed = false;
    bool heads_changed = false;
    uint16_t err_msg = 0u;
    uint8_t err_img = 0xffu;

    EnterCriticalSection(&s->display_lock);
    proven_err_t err = rs_display_handle_msg(&s->disp, sub_type, sub_body);
    if (proven_is_ok(err)) {
        const rs_surface_t *prim = rs_display_primary(&s->disp);
        uint32_t cw = (prim != nullptr) ? prim->width : 0u;
        uint32_t ch = (prim != nullptr) ? prim->height : 0u;
        if (cw != dctx->last_w || ch != dctx->last_h) {
            dctx->last_w = cw;
            dctx->last_h = ch;
            size_changed = true;
        }
        if (s->disp.heads_generation != dctx->last_heads_gen) {
            dctx->last_heads_gen = s->disp.heads_generation;
            heads_changed = true;
        }
    } else {
        err_msg = (s->disp.stats.last_error_msg_type != 0u)
            ? s->disp.stats.last_error_msg_type
            : sub_type;
        err_img = s->disp.stats.last_error_img_type;
    }
    LeaveCriticalSection(&s->display_lock);

    if (!proven_is_ok(err)) {
        if (rs_disp_is_recoverable_err(err)) {
            static LONG s_warn_cnt = 0;
            LONG n = InterlockedIncrement(&s_warn_cnt);
            if (n <= 16 || (n % 64) == 0) {
                if (err_img != 0xffu) {
                    rs_win_log_appendf_utf8(
                        "WARN",
                        "[Display] non-fatal decode failure #%u on %s (msg=%u, img=%s(%u), size=%u): %s [%s]",
                        (unsigned)n,
                        rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg),
                        (unsigned)err_msg,
                        rs_spice_image_type_name(err_img),
                        (unsigned)err_img,
                        (unsigned)sub_body.size,
                        proven_err_message(err),
                        proven_err_name(err));
                } else {
                    rs_win_log_appendf_utf8(
                        "WARN",
                        "[Display] non-fatal command error #%u on %s (msg=%u, size=%u): %s [%s]",
                        (unsigned)n,
                        rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg),
                        (unsigned)err_msg,
                        (unsigned)sub_body.size,
                        proven_err_message(err),
                        proven_err_name(err));
                }
            }
            return PROVEN_OK;
        }
        dctx->err_stage = "decode";
        dctx->err_msg_type = err_msg;
        dctx->err_img_type = err_img;
        dctx->err_msg_size = (uint32_t)sub_body.size;
        return err;
    }

    if (size_changed && dctx->last_w > 0u && dctx->last_h > 0u) {
        rs_win_log_appendf_utf8("INFO", "[Display] Primary surface %ux%u",
                                (unsigned)dctx->last_w, (unsigned)dctx->last_h);
        bool retry_force = false;
        uint32_t fw = 0u, fh = 0u;
        EnterCriticalSection(&s->agent_lock);
        if (s->agent_connected && s->settings.force_resolution) {
            fw = s->settings.forced_width;
            fh = s->settings.forced_height;
            if (dctx->last_w == fw && dctx->last_h == fh) {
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
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
    }
    if (heads_changed || size_changed) {
        rs_sess_post_ui(s, WM_APP_MONITORS_CHANGED, 0, 0);
    }
    if (InterlockedExchange(&s->frame_pending, 1) == 0) {
        rs_sess_post_ui(s, WM_APP_FRAME_READY, 0, 0);
    }
    return PROVEN_OK;
}

DWORD WINAPI rs_disp_thread_fn(LPVOID param) {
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
    rs_disp_msg_ctx_t dctx = {
        .s = s,
        .err_stage = proven_is_ok(init_werr) ? "recv" : "init",
        .err_img_type = 0xffu,
    };
    while (proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->disp_ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            disp_err = err;
            dctx.err_stage = "recv";
            break;
        }

        dctx.err_stage = "common";
        dctx.err_msg_type = 0u;
        dctx.err_img_type = 0xffu;
        dctx.err_msg_size = 0u;
        err = rs_spice_channel_dispatch_msg(
            &s->disp_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), rs_disp_sub_cb, &dctx);
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            disp_err = err;
            if (dctx.err_msg_type == 0u) {
                dctx.err_msg_type = hdr.type;
                dctx.err_msg_size = hdr.size;
            }
            break;
        }
    }

    const char *err_stage = dctx.err_stage;
    uint16_t err_msg_type = dctx.err_msg_type;
    uint8_t err_img_type = dctx.err_img_type;
    uint32_t err_msg_size = dctx.err_msg_size;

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
    rs_win_extra_disp_t *ed;
    uint32_t             last_w;
    uint32_t             last_h;
    uint32_t             last_heads_gen;
} rs_extra_disp_msg_ctx_t;

static proven_err_t rs_extra_disp_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_extra_disp_msg_ctx_t *ec = (rs_extra_disp_msg_ctx_t *)vctx;
    rs_win_extra_disp_t *ed = ec->ed;
    rs_win_session_t *s = ed->parent;
    bool size_changed = false;
    bool heads_changed = false;
    uint16_t err_msg = 0u;
    uint8_t err_img = 0xffu;

    EnterCriticalSection(&ed->lock);
    proven_err_t err = rs_display_handle_msg(&ed->disp, sub_type, sub_body);
    if (proven_is_ok(err)) {
        const rs_surface_t *prim = rs_display_primary(&ed->disp);
        uint32_t cw = (prim != nullptr) ? prim->width : 0u;
        uint32_t ch = (prim != nullptr) ? prim->height : 0u;
        if (cw != ec->last_w || ch != ec->last_h) {
            ec->last_w = cw;
            ec->last_h = ch;
            size_changed = true;
        }
        if (ed->disp.heads_generation != ec->last_heads_gen) {
            ec->last_heads_gen = ed->disp.heads_generation;
            heads_changed = true;
        }
    } else {
        err_msg = (ed->disp.stats.last_error_msg_type != 0u)
            ? ed->disp.stats.last_error_msg_type
            : sub_type;
        err_img = ed->disp.stats.last_error_img_type;
    }
    LeaveCriticalSection(&ed->lock);

    if (!proven_is_ok(err)) {
        if (rs_disp_is_recoverable_err(err)) {
            static LONG s_extra_warn_cnt = 0;
            LONG n = InterlockedIncrement(&s_extra_warn_cnt);
            if (n <= 16 || (n % 64) == 0) {
                rs_win_log_appendf_utf8(
                    "WARN",
                    "[Display#%u] non-fatal error #%u on %s (msg=%u, img=%u, size=%u): %s [%s]",
                    (unsigned)ed->channel_id,
                    (unsigned)n,
                    rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg),
                    (unsigned)err_msg,
                    (unsigned)err_img,
                    (unsigned)sub_body.size,
                    proven_err_message(err),
                    proven_err_name(err));
            }
            return PROVEN_OK;
        }
        return err;
    }
    if (size_changed) {
        rs_win_log_appendf_utf8("INFO", "[Display#%u] Primary surface %ux%u",
                                (unsigned)ed->channel_id, (unsigned)ec->last_w, (unsigned)ec->last_h);
    }
    if (size_changed || heads_changed) {
        rs_sess_post_ui(s, WM_APP_MONITORS_CHANGED, (WPARAM)ed->channel_id, 0);
    }
    if (InterlockedExchange(&ed->frame_pending, 1) == 0) {
        rs_sess_post_ui(s, WM_APP_FRAME_READY, (WPARAM)ed->channel_id, 0);
    }
    return PROVEN_OK;
}

DWORD WINAPI rs_extra_disp_thread_fn(LPVOID param) {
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
    /* H-30: Unique pixmap_cache_id and glz_dict_id per Display channel */
    uint8_t cache_id = (uint8_t)(2u + ed->slot_index);
    proven_err_t init_werr = rs_spice_display_send_init(
        &ed->ch, cache_id, 16u * 1024u * 1024u, cache_id, 0, dl);

    proven_err_t disp_err = proven_is_ok(init_werr) ? PROVEN_OK : init_werr;
    rs_extra_disp_msg_ctx_t ectx = { .ed = ed };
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

        err = rs_spice_channel_dispatch_msg(
            &ed->ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), rs_extra_disp_sub_cb, &ectx);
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

#endif /* _WIN32 */
