/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_log.h"

#include "proven/error.h"

#include <stdio.h>

typedef struct {
    rs_win_session_t  *s;
    rs_inputs_state_t *ist;
} rs_win_aux_ch_ctx_t;

static proven_err_t rs_cur_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_win_aux_ch_ctx_t *ctx = (rs_win_aux_ch_ctx_t *)vctx;
    rs_win_session_t *s = ctx->s;
    EnterCriticalSection(&s->cursor_lock);
    proven_err_t err = rs_cursor_handle_msg(&s->cursor, sub_type, sub_body);
    LeaveCriticalSection(&s->cursor_lock);
    if (proven_is_ok(err)) {
        if (InterlockedExchange(&s->cursor_pending, 1) == 0) {
            rs_sess_post_ui(s, WM_APP_CURSOR_READY, 0, 0);
        }
        return PROVEN_OK;
    }
    if (err == PROVEN_ERR_NOT_FOUND ||
        err == PROVEN_ERR_UNSUPPORTED ||
        err == PROVEN_ERR_INVALID_FORMAT ||
        err == PROVEN_ERR_OVERFLOW ||
        err == PROVEN_ERR_OUT_OF_BOUNDS) {
        static LONG s_cur_warn_cnt = 0;
        LONG n = InterlockedIncrement(&s_cur_warn_cnt);
        if (n <= 8 || (n & (n - 1)) == 0) {
            rs_win_log_appendf_utf8(
                "WARN",
                "[Cursor] non-fatal error #%u on %s (msg=%u, size=%u): %s [%s]",
                (unsigned)n,
                rs_spice_msg_name(RS_SPICE_CH_CURSOR, sub_type),
                (unsigned)sub_type,
                (unsigned)sub_body.size,
                proven_err_message(err),
                proven_err_name(err));
        }
        return PROVEN_OK;
    }
    return err;
}

DWORD WINAPI rs_cursor_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_aux_ch_ctx_t ctx = { .s = s };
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

        err = rs_spice_channel_dispatch_msg(
            &s->cur_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(2000u), rs_cur_sub_cb, &ctx);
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

static proven_err_t rs_inp_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_win_aux_ch_ctx_t *ctx = (rs_win_aux_ch_ctx_t *)vctx;
    return rs_inputs_handle_msg(ctx->ist, sub_type, sub_body);
}

static proven_err_t rs_inp_exec_cmd(
    rs_win_session_t *s,
    rs_inputs_state_t *ist,
    rs_input_tracker_t *trk,
    const rs_win_input_cmd_t *cmd) {
    proven_net_deadline_t dl = proven_net_deadline_in(1000u);
    proven_err_t err = PROVEN_OK;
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
        err = rs_inputs_send_mouse_position(&s->inp_ch, cmd->u1, cmd->u2, trk->mouse_buttons_mask, cmd->u8, dl);
        if (proven_is_ok(err)) ++ist->motions_in_flight;
        return err;
    case RS_INP_CMD_MOUSE_MOTION:
        err = rs_inputs_send_mouse_motion(&s->inp_ch, cmd->dx, cmd->dy, trk->mouse_buttons_mask, dl);
        if (proven_is_ok(err)) ++ist->motions_in_flight;
        return err;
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

DWORD WINAPI rs_inp_thread_fn(LPVOID param) {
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
                rs_win_input_cmd_kind_t k = s->inp_q[s->inp_head].kind;
                if ((k != RS_INP_CMD_MOUSE_POS && k != RS_INP_CMD_MOUSE_MOTION) ||
                    ist.motions_in_flight < 8u) {
                    cmd = s->inp_q[s->inp_head];
                    s->inp_head = (s->inp_head + 1u) % RS_WIN_INP_Q_CAP;
                    --s->inp_count;
                    has = true;
                }
            }
            LeaveCriticalSection(&s->input_lock);
            if (!has) break;
            proven_err_t werr = rs_inp_exec_cmd(s, &ist, &trk, &cmd);
            if (!proven_is_ok(werr)) {
                inp_err = werr;
                err_stage = "send";
                goto inp_done;
            }
        }

        if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) break;

        rs_win_aux_ch_ctx_t inp_ctx = { .s = s, .ist = &ist };
        for (int burst = 0; burst < 4; ++burst) {
            rs_spice_msg_hdr_t hdr;
            proven_mem_t body;
            proven_err_t err = rs_spice_channel_poll_msg(
                &s->inp_ch, s->alloc, 1u, 1000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                inp_err = err;
                err_stage = "recv";
                goto inp_done;
            }
            err = rs_spice_channel_dispatch_msg(
                &s->inp_ch, &hdr, proven_mem_view_from_owned(body),
                proven_net_deadline_in(1000u), rs_inp_sub_cb, &inp_ctx);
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

typedef struct {
    rs_win_session_t   *s;
    rs_webdav_demux_t  *demux;
    rs_webdav_server_t *srv;
    rs_wd_demux_ctx_t  *dctx;
} rs_wd_msg_ctx_t;

static proven_err_t rs_webdav_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_wd_msg_ctx_t *w = (rs_wd_msg_ctx_t *)vctx;
    if (sub_type == RS_SPICE_MSG_PORT_INIT) {
        char pname[128];
        bool opened = false;
        if (proven_is_ok(rs_spice_port_parse_init(sub_body, pname, sizeof(pname), &opened))) {
            rs_win_log_appendf_utf8("INFO", "[WebDAV] Port init: %s (opened=%u)",
                                    pname, (unsigned)opened);
        }
    } else if (sub_type == RS_SPICE_MSG_PORT_EVENT && sub_body.size >= 1u) {
        uint8_t ev = sub_body.ptr[0];
        if (ev == RS_SPICE_PORT_EVENT_CLOSED || ev == RS_SPICE_PORT_EVENT_BREAK) {
            rs_webdav_demux_reset(w->demux);
            rs_webdav_server_close_all(w->srv);
            rs_win_log_appendf_utf8("INFO", "[WebDAV] Port reset (event=%u)", (unsigned)ev);
        }
    } else if (sub_type == RS_SPICE_MSG_SPICEVMC_DATA) {
        proven_err_t err = rs_webdav_demux_feed(w->demux, sub_body, rs_wd_demux_cb, w->dctx);
        InterlockedExchange(&w->s->webdav_reqs, (LONG)w->srv->req_count);
        return err;
    }
    return PROVEN_OK;
}

DWORD WINAPI rs_webdav_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    char share_dir[RS_PROFILE_CA_CAP];
    bool readonly = true;
    EnterCriticalSection(&s->agent_lock);
    /* Serve exactly what the channel was opened with (see wd_active_*). */
    snprintf(share_dir, sizeof(share_dir), "%s", s->wd_active_dir);
    readonly = s->wd_active_ro;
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
    proven_err_t wd_err = rs_spice_channel_write_msg(
        &s->webdav_ch, RS_SPICE_MSGC_PORT_EVENT,
        (proven_mem_view_t){ .ptr = &ev_open, .size = 1u },
        proven_net_deadline_in(3000u));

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
        rs_wd_msg_ctx_t wmsg_ctx = { .s = s, .demux = &demux, .srv = &srv, .dctx = &dctx };
        proven_err_t err2 = rs_spice_channel_dispatch_msg(
            &s->webdav_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), rs_webdav_sub_cb, &wmsg_ctx);
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err2)) {
            wd_err = err2;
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

typedef struct {
    rs_win_scard_ctx_t *sc;
    rs_spice_channel_t *ch;
} rs_scard_msg_ctx_t;

static proven_err_t rs_scard_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_scard_msg_ctx_t *sctx = (rs_scard_msg_ctx_t *)vctx;
    if (sub_type == RS_SPICE_MSG_SMARTCARD_DATA) {
        return rs_win_scard_handle_msg(sctx->sc, sctx->ch, sub_body);
    }
    return PROVEN_OK;
}

DWORD WINAPI rs_scard_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_scard_ctx_t *sc = nullptr;
    if (!rs_win_scard_create(&sc) || sc == nullptr) {
        rs_win_log_append_utf8("WARN", "[Smartcard] Windows PC/SC (winscard.dll) unavailable");
        InterlockedExchange(&s->scard_up, 0);
        return 0u;
    }

    uint32_t rcnt = 0u;
    proven_err_t sc_err = rs_win_scard_sync_readers(sc, &s->scard_ch, &rcnt);
    InterlockedExchange(&s->scard_readers, (LONG)rcnt);
    uint64_t last_poll_ms = GetTickCount64();

    while (proven_is_ok(sc_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        uint64_t now = GetTickCount64();
        if (now - last_poll_ms >= 500u) {
            last_poll_ms = now;
            sc_err = rs_win_scard_sync_readers(sc, &s->scard_ch, &rcnt);
            InterlockedExchange(&s->scard_readers, (LONG)rcnt);
            if (!proven_is_ok(sc_err)) break;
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
        rs_scard_msg_ctx_t smsg_ctx = { .sc = sc, .ch = &s->scard_ch };
        err = rs_spice_channel_dispatch_msg(
            &s->scard_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), rs_scard_sub_cb, &smsg_ctx);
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

#endif /* _WIN32 */
