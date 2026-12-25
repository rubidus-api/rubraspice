/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_codec.h"
#include "win_log.h"

#include "proven/error.h"

#include <stdio.h>
#include <string.h>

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
    if (InterlockedExchange(&s->frame_pending, 1) == 0 &&
        !rs_sess_post_ui(s, WM_APP_FRAME_READY, 0, 0)) {
        InterlockedExchange(&s->frame_pending, 0);   /* a lost notice must not stop every later one */
    }
    return PROVEN_OK;
}


/* ---- Decoding outside the display lock, and stream reports ---- */

static void rs_disp_unlock(void *lock) { LeaveCriticalSection((CRITICAL_SECTION *)lock); }
static void rs_disp_relock(void *lock) { EnterCriticalSection((CRITICAL_SECTION *)lock); }

/* The painter only reads the state, so it may do that while this thread decodes a frame. */
static void rs_disp_attach_hooks(rs_win_session_t *s, rs_display_state_t *disp, CRITICAL_SECTION *lock) {
    EnterCriticalSection(lock);
    disp->unlock_fn = rs_disp_unlock;
    disp->lock_fn = rs_disp_relock;
    disp->lock_ctx = lock;
    disp->mm_clock = &s->mm_clock;
    LeaveCriticalSection(lock);
}

static void rs_disp_send_reports(rs_spice_channel_t *ch, rs_display_state_t *disp, CRITICAL_SECTION *lock) {
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        rs_stream_report_t rep;
        EnterCriticalSection(lock);
        bool have = rs_display_take_stream_report(disp, &rep);
        LeaveCriticalSection(lock);
        if (!have) return;
        uint8_t buf[RS_STREAM_REPORT_BYTES];
        rs_stream_report_encode(&rep, buf);
        if (!proven_is_ok(rs_spice_display_send_stream_report(ch, buf, proven_net_deadline_in(3000u)))) return;
    }
}

/* ---- Video streams: codec preference and what streams tell us ---------- */

enum { RS_VIDEO_DROP_AFTER = 3u, RS_VIDEO_STREAM_LOG_MAX = 24u };

typedef struct {
    uint64_t seen_streams;     /* stats.streams_created already looked at */
    uint8_t  log_codec;        /* last logged stream codec/size, to log changes only */
    uint32_t log_w;
    uint32_t log_h;
    uint32_t logged;
    uint32_t sent_dropped;     /* dropped mask the last preference was built from */
    bool     pref_sent;
    bool     asked;            /* the first preference went out (rs_video_may_send_preference) */
    uint64_t asked_ms;
    rs_video_stuck_t stuck;
} rs_video_track_t;

/* Ask this channel's server for the codecs in preference order. Servers
 * without PREF_VIDEO_CODEC_TYPE pick by their own order (MJPEG first). */
static void rs_video_send_pref(
    rs_win_session_t *s, rs_spice_channel_t *ch, rs_video_track_t *vt, bool log) {
    uint32_t dropped = (uint32_t)InterlockedCompareExchange(&s->video_dropped, 0, 0);
    vt->sent_dropped = dropped;
    if ((ch->channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE)) == 0u) {
        if (log) {
            rs_win_log_append_utf8(
                "INFO", "[Video] Server takes no codec preference (older SPICE server): it picks the stream codec itself");
        }
        return;
    }
    uint8_t pref[RS_VIDEO_PREF_MAX];
    size_t n = rs_video_preference(s->video_dec_mask, dropped, pref, RS_VIDEO_PREF_MAX);
    if (n == 0u) return;
    if (!proven_is_ok(rs_spice_display_send_preferred_video_codecs(ch, pref, n, proven_net_deadline_in(3000u)))) {
        return;
    }
    vt->pref_sent = true;
    InterlockedExchange(&s->video_pref_first, (LONG)pref[0]);
    if (log) {
        char txt[96];
        size_t len = 0u;
        txt[0] = '\0';
        for (size_t i = 0u; i < n; ++i) {
            int w = snprintf(txt + len, sizeof(txt) - len, "%s%s", i > 0u ? " > " : "", rs_video_codec_name(pref[i]));
            if (w < 0 || (size_t)w >= sizeof(txt) - len) break;
            len += (size_t)w;
        }
        rs_win_log_appendf_utf8("INFO", "[Video] Preferred stream codecs sent: %s", txt);
    }
}

/* Called after each display message: logs new streams (codec changes only),
 * the decoder each codec got, what the first stream says about the server,
 * and drops a codec that keeps failing to decode. */
static void rs_video_track(
    rs_win_session_t *s, rs_spice_channel_t *ch, CRITICAL_SECTION *lock,
    rs_display_state_t *disp, rs_video_track_t *vt, uint8_t chan_id, uint16_t msg_type) {
    if (!vt->asked) {
        if (!rs_video_may_send_preference(msg_type)) return;
        vt->asked = true;
        vt->asked_ms = GetTickCount64();
        rs_video_send_pref(s, ch, vt, chan_id == 0u);
    }
    EnterCriticalSection(lock);
    uint64_t created = disp->stats.streams_created;
    uint8_t codec = disp->stats.last_stream_codec;
    uint32_t w = disp->stats.last_stream_w;
    uint32_t h = disp->stats.last_stream_h;
    uint64_t frames[RS_VIDEO_CODEC_SLOTS];
    uint64_t errors[RS_VIDEO_CODEC_SLOTS];
    memcpy(frames, disp->stats.stream_frames_by_codec, sizeof(frames));
    memcpy(errors, disp->stats.stream_errors_by_codec, sizeof(errors));
    uint8_t note_codec = 0u;
    char note_name[128];
    bool have_note = disp->cb_ctx != nullptr &&
        rs_win_codec_take_decoder_note(disp->cb_ctx, &note_codec, note_name, sizeof(note_name));
    LeaveCriticalSection(lock);

    char tag[16] = "";
    if (chan_id != 0u) snprintf(tag, sizeof(tag), "#%u", (unsigned)chan_id);

    if (created != vt->seen_streams) {
        vt->seen_streams = created;
        if (codec != vt->log_codec || w != vt->log_w || h != vt->log_h) {
            vt->log_codec = codec;
            vt->log_w = w;
            vt->log_h = h;
            if (vt->logged < RS_VIDEO_STREAM_LOG_MAX) {
                ++vt->logged;
                rs_win_log_appendf_utf8("INFO", "[Video%s] Stream started: %s %ux%u%s", tag,
                                        rs_video_codec_name(codec), (unsigned)w, (unsigned)h,
                                        vt->logged == RS_VIDEO_STREAM_LOG_MAX ? " (further changes not logged)" : "");
            }
        }
        uint8_t first = (uint8_t)InterlockedCompareExchange(&s->video_pref_first, 0, 0);
        rs_video_verdict_t v = rs_video_judge_stream(codec, first);
        /* a stream that was already on when we connected: chosen before the server read the preference */
        if (v != RS_VIDEO_VERDICT_SERVER_GST && GetTickCount64() - vt->asked_ms < 1000u) v = RS_VIDEO_VERDICT_NONE;
        if (v != RS_VIDEO_VERDICT_NONE &&
            InterlockedCompareExchange(&s->video_verdict, (LONG)v, RS_VIDEO_VERDICT_NONE) == RS_VIDEO_VERDICT_NONE) {
            if (v == RS_VIDEO_VERDICT_SERVER_GST) {
                rs_win_log_appendf_utf8("INFO", "[Video] Server encodes %s: its SPICE server has GStreamer encoders",
                                        rs_video_codec_name(codec));
            } else if (v == RS_VIDEO_VERDICT_SERVER_MJPEG) {
                rs_win_log_appendf_utf8(
                    "INFO",
                    "[Video] Server sent MJPEG although %s was preferred: its SPICE server likely has no GStreamer %s "
                    "encoder (built without GStreamer, plugin missing, or limited by its video-codecs option)",
                    rs_video_codec_name(first), rs_video_codec_name(first));
            } else {
                rs_win_log_append_utf8(
                    "INFO", vt->pref_sent
                        ? "[Video] Streams are MJPEG: this PC has no Media Foundation decoder for H.264, VP8 or VP9"
                        : "[Video] Streams are MJPEG: the server chose it (no codec preference could be sent)");
            }
        }
    }

    if (have_note) {
        rs_win_log_appendf_utf8("INFO", "[Video%s] %s decoder: %s (Media Foundation)", tag,
                                rs_video_codec_name(note_codec), note_name[0] != '\0' ? note_name : "unnamed");
    }

    for (uint8_t c = 0u; c < RS_VIDEO_CODEC_SLOTS; ++c) {
        uint32_t bit = RS_VIDEO_BIT(c);
        uint32_t dropped = (uint32_t)InterlockedCompareExchange(&s->video_dropped, 0, 0);
        if ((dropped & bit) != 0u || !rs_video_should_drop(c, errors[c], frames[c], RS_VIDEO_DROP_AFTER)) continue;
        if (((uint32_t)InterlockedOr(&s->video_dropped, (LONG)bit) & bit) == 0u) {
            uint8_t pref[RS_VIDEO_PREF_MAX];
            size_t n = rs_video_preference(s->video_dec_mask, dropped | bit, pref, RS_VIDEO_PREF_MAX);
            rs_win_log_appendf_utf8("WARN", "[Video] %s frames cannot be decoded here; asking the server for %s instead",
                                    rs_video_codec_name(c), n > 0u ? rs_video_codec_name(pref[0]) : "MJPEG");
        }
    }
    if ((uint32_t)InterlockedCompareExchange(&s->video_dropped, 0, 0) != vt->sent_dropped) {
        rs_video_send_pref(s, ch, vt, false);
    }
    uint8_t stuck = rs_video_stuck(&vt->stuck, vt->sent_dropped, errors, GetTickCount64());
    if (stuck != 0u && InterlockedCompareExchange(&s->video_stuck, 1, 0) == 0) {
        rs_win_log_appendf_utf8("WARN", "[Video] The server keeps sending %s, which cannot be decoded here: that part of "
                                "the screen stands still. On the host, set SPICE_CONVERTER_PREFERRED_FORMAT=I420 for QEMU, "
                                "or allow VP8 or MJPEG", rs_video_codec_name(stuck));
        (void)rs_sess_post_ui(s, WM_APP_VIDEO_STUCK, (WPARAM)stuck, 0);
    }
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

    rs_disp_attach_hooks(s, &s->disp, &s->display_lock);

    EnterCriticalSection(&s->agent_lock);
    rs_spice_image_compression_t pref_comp = s->settings.preferred_compression;
    LeaveCriticalSection(&s->agent_lock);

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(&s->disp_ch, (uint8_t)pref_comp, dl);
    }
    rs_video_track_t vtrack = { 0 };
    proven_err_t init_werr = rs_spice_display_send_init(
        &s->disp_ch, 1u, RS_DISPLAY_PIXMAP_CACHE_PIXELS, 1u, RS_DISPLAY_GLZ_WINDOW_PIXELS, dl);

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
        if (proven_is_ok(err)) rs_disp_send_reports(&s->disp_ch, &s->disp, &s->display_lock);
        if (proven_is_ok(err)) rs_video_track(s, &s->disp_ch, &s->display_lock, &s->disp, &vtrack, 0u, hdr.type);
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
    if (InterlockedExchange(&ed->frame_pending, 1) == 0 &&
        !rs_sess_post_ui(s, WM_APP_FRAME_READY, (WPARAM)ed->channel_id, 0)) {
        InterlockedExchange(&ed->frame_pending, 0);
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

    rs_disp_attach_hooks(s, &ed->disp, &ed->lock);

    EnterCriticalSection(&s->agent_lock);
    rs_spice_image_compression_t pref_comp = s->settings.preferred_compression;
    LeaveCriticalSection(&s->agent_lock);

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((ed->ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(&ed->ch, (uint8_t)pref_comp, dl);
    }
    rs_video_track_t vtrack = { 0 };
    /* H-30: Unique pixmap_cache_id and glz_dict_id per Display channel */
    uint8_t cache_id = (uint8_t)(2u + ed->slot_index);
    proven_err_t init_werr = rs_spice_display_send_init(
        &ed->ch, cache_id, RS_DISPLAY_PIXMAP_CACHE_PIXELS, cache_id, RS_DISPLAY_GLZ_WINDOW_PIXELS, dl);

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
        if (proven_is_ok(err)) rs_disp_send_reports(&ed->ch, &ed->disp, &ed->lock);
        if (proven_is_ok(err)) rs_video_track(s, &ed->ch, &ed->lock, &ed->disp, &vtrack, ed->channel_id, hdr.type);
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
