/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_log.h"

#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    rs_win_session_t *s;
} rs_chunk_push_ctx_t;

static size_t rs_vdagent_chunks_needed(size_t payload_size) {
    if (payload_size > RS_VD_AGENT_MAX_MSG_BYTES) {
        return SIZE_MAX;
    }
    size_t wire = 0u;
    if (PROVEN_CKD_ADD(&wire, (size_t)RS_VD_AGENT_MSG_HDR_SIZE, payload_size)) {
        return SIZE_MAX;
    }
    size_t per = RS_VD_AGENT_MAX_CHUNK_BODY;
    return (wire / per) + ((wire % per) != 0u ? 1u : 0u);
}

static proven_err_t rs_agent_push_chunk_locked_cb(void *vctx, proven_mem_view_t chunk_frame) {
    rs_chunk_push_ctx_t *ctx = (rs_chunk_push_ctx_t *)vctx;
    rs_win_session_t *s = ctx->s;
    if (s->tx_q == nullptr || s->tx_count >= RS_WIN_AGENT_TX_CAP) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    proven_result_mem_mut_t m = s->alloc.alloc_fn(s->alloc.ctx, chunk_frame.size, 8u);
    if (!proven_is_ok(m.err)) return m.err;
    memcpy(m.value.ptr, chunk_frame.ptr, chunk_frame.size);
    size_t tail = (s->tx_head + s->tx_count) % RS_WIN_AGENT_TX_CAP;
    s->tx_q[tail].bytes = m.value.ptr;
    s->tx_q[tail].len = chunk_frame.size;
    ++s->tx_count;
    return PROVEN_OK;
}

proven_err_t rs_agent_queue_msg_locked(
    rs_win_session_t *s,
    uint32_t msg_type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    if (!s->agent_connected || s->tx_q == nullptr) return PROVEN_ERR_INVALID_STATE;
    size_t need = rs_vdagent_chunks_needed(payload.size);
    if (need > RS_WIN_AGENT_TX_CAP - s->tx_count) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    size_t saved_count = s->tx_count;
    rs_chunk_push_ctx_t ctx = { .s = s };
    proven_err_t err = rs_vdagent_chunk_message(
        msg_type, opaque, payload, rs_agent_push_chunk_locked_cb, &ctx);
    if (!proven_is_ok(err)) {
        while (s->tx_count > saved_count) {
            --s->tx_count;
            size_t tail = (s->tx_head + s->tx_count) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[tail].bytes != nullptr) {
                if (s->tx_q[tail].len > 0u) {
                    SecureZeroMemory(s->tx_q[tail].bytes, s->tx_q[tail].len);
                }
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[tail].bytes);
                s->tx_q[tail] = (rs_agent_chunk_node_t){ 0 };
            }
        }
    }
    return err;
}

void rs_agent_clear_tx_locked(rs_win_session_t *s) {
    if (s->tx_q != nullptr) {
        for (size_t i = 0u; i < s->tx_count; ++i) {
            size_t idx = (s->tx_head + i) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[idx].bytes != nullptr) {
                if (s->tx_q[idx].len > 0u) {
                    SecureZeroMemory(s->tx_q[idx].bytes, s->tx_q[idx].len);
                }
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[idx].bytes);
                s->tx_q[idx] = (rs_agent_chunk_node_t){ 0 };
            }
        }
    }
    s->tx_head = 0u;
    s->tx_count = 0u;
    s->agent_client_tokens_pending = 0u;
    s->host_clip_grab_pending = false;
    s->host_clip_release_pending = false;
    s->guest_clip_req_pending = false;
    s->peer_max_clipboard = -1;
    s->dn_prompt_pending = false;
    s->dn_prompt_decided = false;
    s->dn_prompt_accept = false;
}

static uint32_t rs_client_agent_caps(const rs_global_settings_t *settings) {
    uint32_t caps = 0u;
    caps |= (1u << RS_VD_AGENT_CAP_MOUSE_STATE);
    caps |= (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG);
    caps |= (1u << RS_VD_AGENT_CAP_REPLY);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_BY_DEMAND);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
    caps |= (1u << RS_VD_AGENT_CAP_SPARSE_MONITORS_CONFIG);
    caps |= (1u << RS_VD_AGENT_CAP_MAX_CLIPBOARD);
    caps |= (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG_POSITION);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_NO_RELEASE_ON_REGRAB);
    if (settings != nullptr && !settings->file_xfer_enabled) {
        caps |= (1u << RS_VD_AGENT_CAP_FILE_XFER_DISABLED);
    }
    return caps;
}

void rs_agent_queue_caps_locked(rs_win_session_t *s, bool request) {
    uint8_t buf[8];
    if (proven_is_ok(rs_vdagent_encode_announce_caps(request, rs_client_agent_caps(&s->settings), buf))) {
        rs_agent_queue_msg_locked(s, RS_VD_AGENT_ANNOUNCE_CAPABILITIES, 0u,
                                  (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) });
    }
}

void rs_agent_queue_mon_cfg_locked(rs_win_session_t *s, uint32_t w, uint32_t h) {
    uint8_t buf[28];
    if (proven_is_ok(rs_vdagent_encode_monitors_config(w, h, 32u, 0, 0, buf))) {
        rs_agent_queue_msg_locked(s, RS_VD_AGENT_MONITORS_CONFIG, 0u,
                                  (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) });
    }
}

void rs_agent_queue_mon_cfg_multi_locked(
    rs_win_session_t *s,
    const rs_vdagent_mon_cfg_t *mons,
    size_t count) {
    uint8_t buf[8u + RS_VD_AGENT_MAX_MONITORS * 20u];
    size_t len = 0u;
    uint32_t flags = rs_vdagent_caps_has(
        s->agent_peer_caps, 2u, RS_VD_AGENT_CAP_MONITORS_CONFIG_POSITION)
        ? RS_VD_AGENT_CONFIG_MONITORS_FLAG_USE_POS
        : 0u;
    if (proven_is_ok(rs_vdagent_encode_monitors_config_multi(
            mons, count, flags, buf, sizeof(buf), &len))) {
        (void)rs_agent_queue_msg_locked(
            s, RS_VD_AGENT_MONITORS_CONFIG, 0u,
            (proven_mem_view_t){ .ptr = buf, .size = len });
    }
}

static bool rs_agent_has_sel_locked(const rs_win_session_t *s) {
    return rs_vdagent_caps_has(s->agent_peer_caps, 2u, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
}

void rs_agent_queue_xfer_status_locked(rs_win_session_t *s, uint32_t xid, uint32_t status) {
    uint8_t sbuf[8];
    if (proven_is_ok(rs_vdagent_encode_file_xfer_status(xid, status, sbuf))) {
        (void)rs_agent_queue_msg_locked(
            s, RS_VD_AGENT_FILE_XFER_STATUS, 0u,
            (proven_mem_view_t){ .ptr = sbuf, .size = sizeof(sbuf) });
    }
}

proven_err_t rs_agent_on_msg_cb(
    void *vctx,
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    (void)opaque;
    rs_win_session_t *s = (rs_win_session_t *)vctx;

    switch (type) {
    case RS_VD_AGENT_ANNOUNCE_CAPABILITIES: {
        bool req = false;
        uint32_t pcaps[2] = { 0u, 0u };
        size_t nwords = 0u;
        if (!proven_is_ok(rs_vdagent_parse_announce_caps_ex(payload, &req, pcaps, 2u, &nwords))) break;
        bool want_force = false;
        uint32_t fw = 0u, fh = 0u;
        EnterCriticalSection(&s->agent_lock);
        s->agent_peer_caps[0] = pcaps[0];
        s->agent_peer_caps[1] = pcaps[1];
        s->have_peer_caps = true;
        if (req) rs_agent_queue_caps_locked(s, false);
        if (rs_vdagent_caps_has(pcaps, 2u, RS_VD_AGENT_CAP_MAX_CLIPBOARD)) {
            uint8_t mbuf[4];
            if (proven_is_ok(rs_vdagent_encode_max_clipboard((int32_t)RS_WIN_CLIP_MAX_BYTES, mbuf))) {
                (void)rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_MAX_CLIPBOARD, 0u,
                    (proven_mem_view_t){ .ptr = mbuf, .size = sizeof(mbuf) });
            }
        }
        if (s->settings.force_resolution) {
            want_force = true;
            fw = s->settings.forced_width;
            fh = s->settings.forced_height;
            s->last_forced_w = fw;
            s->last_forced_h = fh;
            s->forced_attempts = 1u;
            s->last_forced_ms = GetTickCount64();
            rs_agent_queue_mon_cfg_locked(s, fw, fh);
        }
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_appendf_utf8("INFO", "[vdagent] Peer capabilities=0x%08x%08x (selection=%u, lf=%u, mon_cfg=%u, max_cb=%u)",
                                (unsigned)pcaps[1], (unsigned)pcaps[0],
                                rs_vdagent_caps_has(pcaps, 2u, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION) ? 1u : 0u,
                                rs_vdagent_caps_has(pcaps, 2u, RS_VD_AGENT_CAP_GUEST_LINEEND_LF) ? 1u : 0u,
                                rs_vdagent_caps_has(pcaps, 2u, RS_VD_AGENT_CAP_MONITORS_CONFIG) ? 1u : 0u,
                                rs_vdagent_caps_has(pcaps, 2u, RS_VD_AGENT_CAP_MAX_CLIPBOARD) ? 1u : 0u);
        if (want_force) {
            rs_win_log_appendf_utf8("INFO", "[vdagent] Enforcing guest resolution %ux%u",
                                    (unsigned)fw, (unsigned)fh);
        }
        break;
    }

    case RS_VD_AGENT_MAX_CLIPBOARD: {
        int32_t max_cb = -1;
        if (!proven_is_ok(rs_vdagent_parse_max_clipboard(payload, &max_cb))) break;
        EnterCriticalSection(&s->agent_lock);
        s->peer_max_clipboard = max_cb;
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    case RS_VD_AGENT_CLIPBOARD_GRAB: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST);
        bool has_utf8 = false;
        if (allowed && proven_is_ok(rs_vdagent_clipboard_grab_has_type(
                has_sel, payload, &sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT, &has_utf8)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD && has_utf8) {
            uint8_t req_buf[8];
            size_t req_len = 0u;
            if (proven_is_ok(rs_vdagent_encode_clipboard_request(
                    has_sel, sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                    req_buf, sizeof(req_buf), &req_len)) &&
                proven_is_ok(rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_CLIPBOARD_REQUEST, 0u,
                    (proven_mem_view_t){ .ptr = req_buf, .size = req_len }))) {
                s->guest_clip_req_pending = true;
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    case RS_VD_AGENT_CLIPBOARD_RELEASE: {
        char *old_guest = nullptr;
        size_t old_len = 0u;
        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        uint8_t sel = (!has_sel || payload.size < 1u || payload.ptr == nullptr)
            ? RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD
            : payload.ptr[0];
        if (sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
            s->guest_clip_req_pending = false;
            old_guest = s->guest_clip_utf8;
            old_len = s->guest_clip_len;
            s->guest_clip_utf8 = nullptr;
            s->guest_clip_len = 0u;
        }
        LeaveCriticalSection(&s->agent_lock);
        if (old_guest != nullptr) {
            if (old_len > 0u) SecureZeroMemory(old_guest, old_len);
            s->alloc.free_fn(s->alloc.ctx, old_guest);
        }
        break;
    }

    case RS_VD_AGENT_CLIPBOARD_REQUEST: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        uint32_t rtype = RS_VD_AGENT_CLIPBOARD_NONE;
        bool has_sel = false;
        bool guest_crlf = false;
        int32_t peer_max = -1;
        char *clip_copy = nullptr;
        size_t clip_len = 0u;

        EnterCriticalSection(&s->agent_lock);
        has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_HOST_TO_GUEST);
        bool parsed_req = proven_is_ok(rs_vdagent_parse_clipboard_request(has_sel, payload, &sel, &rtype));
        if (allowed && parsed_req &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD &&
            rtype == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT &&
            s->host_clip_utf8 != nullptr) {
            guest_crlf = rs_vdagent_caps_has(s->agent_peer_caps, 2u, RS_VD_AGENT_CAP_GUEST_LINEEND_CRLF);
            peer_max = s->peer_max_clipboard;
            proven_result_mem_mut_t cm_res = s->alloc.alloc_fn(s->alloc.ctx, s->host_clip_len + 1u, 1u);
            if (proven_is_ok(cm_res.err)) {
                clip_len = s->host_clip_len;
                if (clip_len > 0u) memcpy(cm_res.value.ptr, s->host_clip_utf8, clip_len);
                cm_res.value.ptr[clip_len] = '\0';
                clip_copy = (char *)cm_res.value.ptr;
            }
        }
        LeaveCriticalSection(&s->agent_lock);

        proven_mem_t cmsg = { 0 };
        if (clip_copy != nullptr) {
            proven_u8str_t norm = { 0 };
            proven_u8str_view_t src_v = {
                .ptr = (const uint8_t *)clip_copy,
                .size = clip_len,
            };
            if (proven_is_ok(rs_vdagent_normalize_line_endings(s->alloc, src_v, guest_crlf, &norm))) {
                proven_u8str_view_t nv = proven_u8str_as_view(&norm);
                size_t cap_lim = RS_WIN_CLIP_MAX_BYTES * 2u;
                if (peer_max > 0 && (size_t)peer_max < cap_lim) cap_lim = (size_t)peer_max;
                if (peer_max != 0 && nv.size <= cap_lim) {
                    (void)rs_vdagent_encode_clipboard_data(
                        has_sel, sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                        (proven_mem_view_t){ .ptr = nv.ptr, .size = nv.size },
                        s->alloc, &cmsg);
                }
                if (nv.size > 0u) SecureZeroMemory((void *)(uintptr_t)nv.ptr, nv.size);
                proven_u8str_destroy(s->alloc, &norm);
            }
            if (clip_len > 0u) SecureZeroMemory(clip_copy, clip_len);
            s->alloc.free_fn(s->alloc.ctx, clip_copy);
        }

        if (parsed_req) {
            proven_err_t qerr = PROVEN_ERR_INVALID_FORMAT;
            EnterCriticalSection(&s->agent_lock);
            if (cmsg.ptr != nullptr && s->agent_connected) {
                qerr = rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_CLIPBOARD, 0u, proven_mem_view_from_owned(cmsg));
            }
            LeaveCriticalSection(&s->agent_lock);
            if (cmsg.ptr != nullptr) {
                if (cmsg.size > 0u) SecureZeroMemory(cmsg.ptr, cmsg.size);
                s->alloc.free_fn(s->alloc.ctx, cmsg.ptr);
                cmsg = (proven_mem_t){ 0 };
            }
            if (!proven_is_ok(qerr)) {
                proven_mem_t empty_msg = { 0 };
                if (proven_is_ok(rs_vdagent_encode_clipboard_data(
                        has_sel, sel, RS_VD_AGENT_CLIPBOARD_NONE,
                        (proven_mem_view_t){ 0 }, s->alloc, &empty_msg))) {
                    EnterCriticalSection(&s->agent_lock);
                    if (s->agent_connected) {
                        (void)rs_agent_queue_msg_locked(
                            s, RS_VD_AGENT_CLIPBOARD, 0u, proven_mem_view_from_owned(empty_msg));
                    }
                    LeaveCriticalSection(&s->agent_lock);
                    s->alloc.free_fn(s->alloc.ctx, empty_msg.ptr);
                }
            }
        } else if (cmsg.ptr != nullptr) {
            if (cmsg.size > 0u) SecureZeroMemory(cmsg.ptr, cmsg.size);
            s->alloc.free_fn(s->alloc.ctx, cmsg.ptr);
        }
        break;
    }

    case RS_VD_AGENT_CLIPBOARD: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        uint32_t ctype = RS_VD_AGENT_CLIPBOARD_NONE;
        proven_mem_view_t cdata = { 0 };
        bool notify_clip = false;
        size_t clen = 0u;

        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST);
        bool req_ok = s->guest_clip_req_pending;
        bool parsed = proven_is_ok(rs_vdagent_parse_clipboard_data(has_sel, payload, &sel, &ctype, &cdata));
        if (parsed && sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
            s->guest_clip_req_pending = false;
        }
        LeaveCriticalSection(&s->agent_lock);

        if (allowed && req_ok && parsed &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD &&
            ctype == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT &&
            cdata.size <= RS_WIN_CLIP_MAX_BYTES) {
            /* Strip optional trailing NULs sent by some agents before normalizing. */
            while (cdata.size > 0u && cdata.ptr[cdata.size - 1u] == 0u) {
                --cdata.size;
            }
            proven_u8str_t norm = { 0 };
            if (proven_is_ok(rs_vdagent_normalize_line_endings(
                    s->alloc, (proven_u8str_view_t){ .ptr = cdata.ptr, .size = cdata.size }, true, &norm))) {
                proven_u8str_view_t nv = proven_u8str_as_view(&norm);
                proven_result_mem_mut_t cm_res = s->alloc.alloc_fn(s->alloc.ctx, nv.size + 1u, 1u);
                if (proven_is_ok(cm_res.err)) {
                    if (nv.size > 0u) memcpy(cm_res.value.ptr, nv.ptr, nv.size);
                    cm_res.value.ptr[nv.size] = '\0';
                    char *old_guest = nullptr;
                    size_t old_len = 0u;
                    EnterCriticalSection(&s->agent_lock);
                    if (s->agent_connected) {
                        old_guest = s->guest_clip_utf8;
                        old_len = s->guest_clip_len;
                        s->guest_clip_utf8 = (char *)cm_res.value.ptr;
                        s->guest_clip_len = nv.size;
                        clen = nv.size;
                        notify_clip = true;
                    }
                    LeaveCriticalSection(&s->agent_lock);
                    if (!notify_clip) {
                        if (nv.size > 0u) SecureZeroMemory(cm_res.value.ptr, nv.size);
                        s->alloc.free_fn(s->alloc.ctx, cm_res.value.ptr);
                    } else if (old_guest != nullptr) {
                        if (old_len > 0u) SecureZeroMemory(old_guest, old_len);
                        s->alloc.free_fn(s->alloc.ctx, old_guest);
                    }
                }
                if (nv.size > 0u) SecureZeroMemory((void *)(uintptr_t)nv.ptr, nv.size);
                proven_u8str_destroy(s->alloc, &norm);
            }
        }
        if (notify_clip) {
            rs_sess_post_ui(s, WM_APP_CLIPBOARD_DATA, 0, 0);
            rs_win_log_appendf_utf8("INFO", "[Clipboard] Received %zu bytes UTF-8 from guest", clen);
        }
        break;
    }

    case RS_VD_AGENT_FILE_XFER_START:
    case RS_VD_AGENT_FILE_XFER_DATA:
    case RS_VD_AGENT_FILE_XFER_STATUS:
        rs_xfer_handle_agent_msg(s, type, payload);
        break;

    default:
        break;
    }
    return PROVEN_OK;
}

proven_err_t rs_main_service_agent_tx(rs_win_session_t *s) {
    proven_net_deadline_t dl = proven_net_deadline_in(2000u);

    /* 1. Start agent token negotiation & announce caps if newly connected */
    bool need_start = false;
    uint32_t send_client_tokens = 0u;
    EnterCriticalSection(&s->agent_lock);
    if (s->agent_connected && !s->agent_started) {
        s->agent_started = true;
        need_start = true;
        rs_agent_queue_caps_locked(s, true);
    }
    if (s->agent_connected && s->agent_client_tokens_pending >= 4u) {
        send_client_tokens = s->agent_client_tokens_pending;
        s->agent_client_tokens_pending = 0u;
    }
    if (s->agent_connected && s->have_peer_caps) {
        if (s->pending_mon_cfg) {
            s->pending_mon_cfg = false;
            rs_agent_queue_mon_cfg_locked(s, s->pending_mon_w, s->pending_mon_h);
        }
        if (s->pending_mon_multi_count > 0u) {
            size_t cnt = s->pending_mon_multi_count;
            s->pending_mon_multi_count = 0u;
            rs_agent_queue_mon_cfg_multi_locked(s, s->pending_mon_multi, cnt);
        }
        if (s->host_clip_grab_pending) {
            s->host_clip_grab_pending = false;
            bool has_sel = rs_agent_has_sel_locked(s);
            uint32_t tlist[1] = { RS_VD_AGENT_CLIPBOARD_UTF8_TEXT };
            uint8_t gbuf[8];
            size_t glen = 0u;
            if (proven_is_ok(rs_vdagent_encode_clipboard_grab(
                    has_sel, RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD,
                    tlist, 1u, gbuf, sizeof(gbuf), &glen))) {
                (void)rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_CLIPBOARD_GRAB, 0u,
                    (proven_mem_view_t){ .ptr = gbuf, .size = glen });
            }
        }
        if (s->host_clip_release_pending) {
            s->host_clip_release_pending = false;
            bool has_sel = rs_agent_has_sel_locked(s);
            uint8_t rbuf[4];
            size_t rlen = 0u;
            if (proven_is_ok(rs_vdagent_encode_clipboard_release(
                    has_sel, RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD,
                    rbuf, sizeof(rbuf), &rlen))) {
                (void)rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_CLIPBOARD_RELEASE, 0u,
                    (proven_mem_view_t){ .ptr = rbuf, .size = rlen });
            }
        }
    }
    LeaveCriticalSection(&s->agent_lock);

    if (need_start) {
        uint8_t st_buf[4];
        rs_put_u32_le(st_buf, 32u); /* Initial client token budget */
        proven_err_t err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_START,
            (proven_mem_view_t){ .ptr = st_buf, .size = sizeof(st_buf) }, dl);
        if (!proven_is_ok(err)) return err;
    }
    if (send_client_tokens > 0u) {
        uint8_t tk_buf[4];
        rs_put_u32_le(tk_buf, send_client_tokens);
        proven_err_t err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_TOKEN,
            (proven_mem_view_t){ .ptr = tk_buf, .size = sizeof(tk_buf) }, dl);
        if (!proven_is_ok(err)) return err;
    }

    /* 2. Drive file transfers (cancellations, download prompts, uploads) */
    rs_xfer_service_tx(s);

    /* 3. Flush queued agent chunks paced by agent_server_tokens */
    for (int burst = 0; burst < 16 && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0; ++burst) {
        rs_agent_chunk_node_t node = { 0 };
        EnterCriticalSection(&s->agent_lock);
        if (s->agent_connected && s->tx_count > 0u && s->agent_server_tokens > 0u) {
            node = s->tx_q[s->tx_head];
            s->tx_q[s->tx_head] = (rs_agent_chunk_node_t){ 0 };
            s->tx_head = (s->tx_head + 1u) % RS_WIN_AGENT_TX_CAP;
            --s->tx_count;
            --s->agent_server_tokens;
        }
        LeaveCriticalSection(&s->agent_lock);
        if (node.bytes == nullptr) break;
        proven_err_t werr = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_DATA,
            (proven_mem_view_t){ .ptr = node.bytes, .size = node.len }, dl);
        if (node.len > 0u) SecureZeroMemory(node.bytes, node.len);
        s->alloc.free_fn(s->alloc.ctx, node.bytes);
        if (!proven_is_ok(werr)) return werr;
    }
    return PROVEN_OK;
}

void rs_win_session_send_monitors_config(rs_win_session_t *s, uint32_t width, uint32_t height) {
    if (s == nullptr || width < RS_FORCED_W_MIN || height < RS_FORCED_H_MIN) return;
    if (width > RS_FORCED_W_MAX) width = RS_FORCED_W_MAX;
    if (height > RS_FORCED_H_MAX) height = RS_FORCED_H_MAX;
    EnterCriticalSection(&s->agent_lock);
    s->pending_mon_w = width;
    s->pending_mon_h = height;
    s->pending_mon_cfg = true;
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_send_monitors_config_multi(
    rs_win_session_t *s,
    const rs_vdagent_mon_cfg_t *mons,
    size_t count) {
    if (s == nullptr || mons == nullptr || count == 0u || count > RS_WIN_MAX_MONITORS) {
        return;
    }
    rs_vdagent_mon_cfg_t clean[RS_WIN_MAX_MONITORS] = { 0 };
    for (size_t i = 0u; i < count; ++i) {
        clean[i] = mons[i];
        if (clean[i].width > 0u && clean[i].height > 0u) {
            if (clean[i].width < RS_FORCED_W_MIN) clean[i].width = RS_FORCED_W_MIN;
            if (clean[i].width > RS_FORCED_W_MAX) clean[i].width = RS_FORCED_W_MAX;
            if (clean[i].height < RS_FORCED_H_MIN) clean[i].height = RS_FORCED_H_MIN;
            if (clean[i].height > RS_FORCED_H_MAX) clean[i].height = RS_FORCED_H_MAX;
            if (clean[i].depth == 0u) clean[i].depth = 32u;
        } else {
            clean[i].width = 0u;
            clean[i].height = 0u;
            clean[i].depth = 0u;
            clean[i].x = 0;
            clean[i].y = 0;
        }
    }
    EnterCriticalSection(&s->agent_lock);
    memcpy(s->pending_mon_multi, clean, sizeof(clean));
    s->pending_mon_multi_count = count;
    s->pending_mon_cfg = false;
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_set_host_clipboard_utf8(rs_win_session_t *s, const char *utf8, size_t len) {
    if (s == nullptr || utf8 == nullptr || len > RS_WIN_CLIP_MAX_BYTES) return;
    EnterCriticalSection(&s->agent_lock);
    rs_clipboard_mode_t cm = s->settings.clipboard_mode;
    if (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_HOST_TO_GUEST) {
        proven_result_mem_mut_t mem = s->alloc.alloc_fn(s->alloc.ctx, len + 1u, 1u);
        if (proven_is_ok(mem.err)) {
            if (len > 0u) memcpy(mem.value.ptr, utf8, len);
            mem.value.ptr[len] = '\0';
            if (s->host_clip_utf8 != nullptr) {
                if (s->host_clip_len > 0u) SecureZeroMemory(s->host_clip_utf8, s->host_clip_len);
                s->alloc.free_fn(s->alloc.ctx, s->host_clip_utf8);
            }
            s->host_clip_utf8 = (char *)mem.value.ptr;
            s->host_clip_len = len;
            s->host_clip_release_pending = false;
            if (s->agent_connected) {
                s->host_clip_grab_pending = true;
            }
        }
    }
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_clear_host_clipboard(rs_win_session_t *s) {
    if (s == nullptr) return;
    char *old_host = nullptr;
    size_t old_len = 0u;
    EnterCriticalSection(&s->agent_lock);
    old_host = s->host_clip_utf8;
    old_len = s->host_clip_len;
    s->host_clip_utf8 = nullptr;
    s->host_clip_len = 0u;
    s->host_clip_grab_pending = false;
    rs_clipboard_mode_t cm = s->settings.clipboard_mode;
    if (s->agent_connected && (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_HOST_TO_GUEST)) {
        s->host_clip_release_pending = true;
    }
    LeaveCriticalSection(&s->agent_lock);
    if (old_host != nullptr) {
        if (old_len > 0u) SecureZeroMemory(old_host, old_len);
        s->alloc.free_fn(s->alloc.ctx, old_host);
    }
}

bool rs_win_session_take_guest_clipboard_utf8(rs_win_session_t *s, char **out_utf8, size_t *out_len) {
    if (s == nullptr || out_utf8 == nullptr || out_len == nullptr) return false;
    *out_utf8 = nullptr;
    *out_len = 0u;
    EnterCriticalSection(&s->agent_lock);
    if (s->guest_clip_utf8 != nullptr) {
        *out_utf8 = s->guest_clip_utf8;
        *out_len = s->guest_clip_len;
        s->guest_clip_utf8 = nullptr;
        s->guest_clip_len = 0u;
    }
    LeaveCriticalSection(&s->agent_lock);
    return *out_utf8 != nullptr;
}

bool rs_win_session_is_vdagent_connected(rs_win_session_t *s) {
    if (s == nullptr) return false;
    EnterCriticalSection(&s->agent_lock);
    bool conn = s->agent_connected;
    LeaveCriticalSection(&s->agent_lock);
    return conn;
}

bool rs_win_session_is_webdav_connected(rs_win_session_t *s) {
    if (s == nullptr) return false;
    return InterlockedCompareExchange(&s->webdav_up, 0, 0) != 0;
}

bool rs_win_session_get_webdav_active(
    rs_win_session_t *s, char *out_dir, size_t dir_cap, bool *out_readonly) {
    if (out_dir != nullptr && dir_cap > 0u) out_dir[0] = '\0';
    if (out_readonly != nullptr) *out_readonly = true;
    if (s == nullptr || !rs_win_session_is_webdav_connected(s)) return false;
    EnterCriticalSection(&s->agent_lock);
    if (out_dir != nullptr && dir_cap > 0u) snprintf(out_dir, dir_cap, "%s", s->wd_active_dir);
    if (out_readonly != nullptr) *out_readonly = s->wd_active_ro;
    LeaveCriticalSection(&s->agent_lock);
    return true;
}

#endif /* _WIN32 */
