/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session.h"
#include "win_codec.h"
#include "win_log.h"

#include "proven/error.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

enum {
    RS_WIN_INP_Q_CAP = 256u,
    RS_WIN_CA_MAX_BYTES = (1024u * 1024u),
};

struct rs_win_session {
    proven_allocator_t     alloc;
    HWND                   notify_hwnd;
    rs_profile_t           profile;
    bool                   allow_plaintext;
    char                   temp_password[256];
    volatile LONG          stop_req;
    volatile LONG          frame_pending;
    volatile LONG          cursor_pending;
    volatile LONG          abs_mouse;

    CRITICAL_SECTION       state_lock;
    rs_win_session_phase_t phase;
    wchar_t                status_msg[384];

    CRITICAL_SECTION       display_lock;
    rs_display_state_t     disp;
    rs_win_codec_ctx_t    *codec;

    CRITICAL_SECTION       cursor_lock;
    rs_cursor_state_t      cursor;

    CRITICAL_SECTION       input_lock;
    HANDLE                 input_event;
    rs_win_input_cmd_t     inp_q[RS_WIN_INP_Q_CAP];
    size_t                 inp_head;
    size_t                 inp_count;

    rs_spice_channel_t     main_ch;
    rs_spice_channel_t     disp_ch;
    rs_spice_channel_t     cur_ch;
    rs_spice_channel_t     inp_ch;
    bool                   has_cur;
    bool                   has_inp;

    HANDLE                 main_th;
    HANDLE                 disp_th;
    HANDLE                 cur_th;
    HANDLE                 inp_th;
};

static void rs_sess_set_status(
    rs_win_session_t *s,
    rs_win_session_phase_t phase,
    const wchar_t *msg) {
    EnterCriticalSection(&s->state_lock);
    s->phase = phase;
    if (msg != nullptr) {
        wcsncpy(s->status_msg, msg, 383u);
        s->status_msg[383] = L'\0';
    }
    LeaveCriticalSection(&s->state_lock);
    if (s->notify_hwnd != nullptr) {
        PostMessageW(s->notify_hwnd, WM_APP_SESSION_STATE, (WPARAM)phase, 0);
    }
}

static void rs_sess_set_utf8_status(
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

    DWORD got = 0u;
    BOOL ok = ReadFile(hf, mem.value.ptr, (DWORD)fsz.QuadPart, &got, nullptr);
    DWORD rd_err = ok ? 0u : GetLastError();
    CloseHandle(hf);
    if (!ok || got != (DWORD)fsz.QuadPart) {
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

static proven_err_t rs_cur_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body);

static proven_err_t rs_inp_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body);

static proven_err_t rs_main_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body);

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
    if (proven_is_ok(err) && InterlockedExchange(&s->cursor_pending, 1) == 0 &&
        s->notify_hwnd != nullptr) {
        PostMessageW(s->notify_hwnd, WM_APP_CURSOR_READY, 0, 0);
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
    if (proven_is_ok(err) && !handled && msg_type == RS_SPICE_MSG_MAIN_MOUSE_MODE && body.size >= 8u) {
        uint32_t cur_mode = rs_get_u32_le(body.ptr + 4u);
        InterlockedExchange(&s->abs_mouse, (cur_mode == 2u) ? 1 : 0);
    }
    return err;
}

static DWORD WINAPI rs_disp_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_codec_ctx_t *codec = nullptr;
    if (proven_is_ok(rs_win_codec_create(&codec)) && codec != nullptr) {
        EnterCriticalSection(&s->display_lock);
        s->codec = codec;
        s->disp.decode_jpeg_fn = rs_win_decode_jpeg;
        s->disp.decode_video_fn = rs_win_decode_video;
        s->disp.cb_ctx = codec;
        LeaveCriticalSection(&s->display_lock);
    }

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(
            &s->disp_ch, RS_SPICE_IMAGE_COMPRESSION_LZ, dl);
    }
    (void)rs_spice_display_send_init(
        &s->disp_ch, 1u, 16u * 1024u * 1024u, 1u, 0, dl);

    proven_err_t disp_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint8_t err_img_type = 0xffu;
    uint32_t err_msg_size = 0u;
    uint32_t last_w = 0u, last_h = 0u;
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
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
            }
            if (proven_is_ok(err) && s->notify_hwnd != nullptr) {
                if (size_changed) {
                    PostMessageW(s->notify_hwnd, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
                }
                if (InterlockedExchange(&s->frame_pending, 1) == 0) {
                    PostMessageW(s->notify_hwnd, WM_APP_FRAME_READY, 0, 0);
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
    }

    EnterCriticalSection(&s->display_lock);
    s->disp.decode_jpeg_fn = nullptr;
    s->disp.decode_video_fn = nullptr;
    s->disp.cb_ctx = nullptr;
    rs_win_codec_ctx_t *old_c = s->codec;
    s->codec = nullptr;
    LeaveCriticalSection(&s->display_lock);
    if (old_c != nullptr) rs_win_codec_destroy(old_c);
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
    return 0u;
}

static void rs_inp_exec_cmd(
    rs_win_session_t *s,
    rs_input_tracker_t *trk,
    const rs_win_input_cmd_t *cmd) {
    proven_net_deadline_t dl = proven_net_deadline_in(1000u);
    switch (cmd->kind) {
    case RS_INP_CMD_KEY_DOWN:
        rs_input_tracker_on_key(trk, cmd->u1, true);
        (void)rs_inputs_send_key_down(&s->inp_ch, cmd->u1, dl);
        break;
    case RS_INP_CMD_KEY_UP:
        rs_input_tracker_on_key(trk, cmd->u1, false);
        (void)rs_inputs_send_key_up(&s->inp_ch, cmd->u1, dl);
        break;
    case RS_INP_CMD_KEY_MODIFIERS:
        (void)rs_inputs_send_key_modifiers(&s->inp_ch, cmd->u1, dl);
        break;
    case RS_INP_CMD_MOUSE_POS:
        (void)rs_inputs_send_mouse_position(&s->inp_ch, cmd->u1, cmd->u2, trk->mouse_buttons_mask, cmd->u8, dl);
        break;
    case RS_INP_CMD_MOUSE_MOTION:
        (void)rs_inputs_send_mouse_motion(&s->inp_ch, cmd->dx, cmd->dy, trk->mouse_buttons_mask, dl);
        break;
    case RS_INP_CMD_MOUSE_PRESS:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, true);
        (void)rs_inputs_send_mouse_press(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
        break;
    case RS_INP_CMD_MOUSE_RELEASE:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, false);
        (void)rs_inputs_send_mouse_release(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
        break;
    case RS_INP_CMD_CTRL_ALT_DEL:
        (void)rs_inputs_send_ctrl_alt_del(&s->inp_ch, dl);
        break;
    case RS_INP_CMD_RELEASE_ALL:
        (void)rs_input_tracker_release_all(trk, &s->inp_ch, dl);
        break;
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

        for (;;) {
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
            rs_inp_exec_cmd(s, &trk, &cmd);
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
    (void)rs_input_tracker_release_all(&trk, &s->inp_ch, proven_net_deadline_in(250u));
    return 0u;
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
            proven_mem_wipe((proven_mem_mut_t){
                .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
            });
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
        .password = proven_u8str_view_from_cstr(s->temp_password),
        .connection_id = 0u,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0u,
        .timeout_ms = 5000u,
        .use_tls = s->profile.use_tls,
        .allow_insecure_plaintext = s->allow_plaintext,
        .ca_pem = proven_mem_view_from_owned(ca_pem),
        .tls_hostname = proven_u8str_view_from_cstr(s->profile.host),
        .diag = &diag,
    };

    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    proven_err_t err = rs_spice_channel_connect(s->alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        char dmsg[384];
        rs_spice_format_diag(&diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        return 0u;
    }

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Connected to %s:%u (mini_header=%u, common_caps=0x%x)",
        s->profile.host,
        (unsigned)s->profile.port,
        s->main_ch.mini_header ? 1u : 0u,
        (unsigned)s->main_ch.common_caps);

    rs_spice_main_init_t minit = { 0 };
    bool got_init = false;
    uint16_t init_last_type = 0u;
    uint32_t init_last_size = 0u;
    proven_err_t init_err = PROVEN_OK;
    proven_net_deadline_t dl = proven_net_deadline_in(5000u);
    for (int step = 0; step < 16; ++step) {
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
        if (proven_is_ok(err) && !handled && hdr.type == RS_SPICE_MSG_MAIN_INIT) {
            err = rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit);
            got_init = proven_is_ok(err);
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        if (got_init) break;
    }

    if (!got_init || minit.session_id == 0u) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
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
        return 0u;
    }

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Initialized (session_id=0x%x, mouse_mode=%u, supported=0x%x)",
        (unsigned)minit.session_id,
        (unsigned)minit.current_mouse_mode,
        (unsigned)minit.supported_mouse_modes);

    InterlockedExchange(&s->abs_mouse, (minit.current_mouse_mode == 2u) ? 1 : 0);
    if (minit.current_mouse_mode != 2u && (minit.supported_mouse_modes & 2u) != 0u) {
        uint8_t mm_req[4];
        rs_put_u32_le(mm_req, 2u);
        (void)rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
            (proven_mem_view_t){ .ptr = mm_req, .size = 4u }, dl);
    }
    (void)rs_spice_main_send_attach_channels(&s->main_ch, dl);

    rs_spice_diag_t disp_diag = { 0 };
    rs_spice_connect_options_t disp_opt = opt;
    disp_opt.connection_id = minit.session_id;
    disp_opt.channel_type = RS_SPICE_CH_DISPLAY;
    disp_opt.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION);
    disp_opt.diag = &disp_diag;
    err = rs_spice_channel_connect(s->alloc, &disp_opt, &s->disp_ch, &lerr);
    if (!proven_is_ok(err)) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        char dmsg[384];
        rs_spice_format_diag(&disp_diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        return 0u;
    }
    rs_win_log_appendf_utf8("INFO", "[Display] Connected (channel_caps=0x%x)",
                            (unsigned)s->disp_ch.channel_caps);

    rs_spice_diag_t cur_diag = { 0 };
    rs_spice_connect_options_t cur_opt = opt;
    cur_opt.connection_id = minit.session_id;
    cur_opt.channel_type = RS_SPICE_CH_CURSOR;
    cur_opt.diag = &cur_diag;
    s->has_cur = proven_is_ok(rs_spice_channel_connect(s->alloc, &cur_opt, &s->cur_ch, &lerr));
    if (s->has_cur) {
        rs_win_log_append_utf8("INFO", "[Cursor] Connected");
    } else {
        char wmsg[384];
        rs_spice_format_diag(&cur_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
        rs_win_log_append_utf8("WARN", wmsg);
    }

    rs_spice_diag_t inp_diag = { 0 };
    rs_spice_connect_options_t inp_opt = opt;
    inp_opt.connection_id = minit.session_id;
    inp_opt.channel_type = RS_SPICE_CH_INPUTS;
    inp_opt.diag = &inp_diag;
    s->has_inp = proven_is_ok(rs_spice_channel_connect(s->alloc, &inp_opt, &s->inp_ch, &lerr));
    if (s->has_inp) {
        rs_win_log_append_utf8("INFO", "[Inputs] Connected");
    } else {
        char wmsg[384];
        rs_spice_format_diag(&inp_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
        rs_win_log_append_utf8("WARN", wmsg);
    }

    /* All channels authenticated: scrub temporary password & CA buffer immediately. */
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    if (ca_pem.size > 0u) {
        s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        ca_pem = (proven_mem_t){ 0 };
    }

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->disp_th = CreateThread(nullptr, 0u, rs_disp_thread_fn, s, 0u, nullptr);
        if (s->has_cur) s->cur_th = CreateThread(nullptr, 0u, rs_cursor_thread_fn, s, 0u, nullptr);
        if (s->has_inp) s->inp_th = CreateThread(nullptr, 0u, rs_inp_thread_fn, s, 0u, nullptr);
        rs_sess_set_status(s, RS_SESS_CONNECTED, L"Connected");
    }

    bool server_error = false;
    proven_err_t main_err = PROVEN_OK;
    const char *main_stage = "recv";
    uint16_t main_msg_type = 0u;
    uint32_t main_msg_size = 0u;
    rs_win_ch_ctx_t main_ctx = { .s = s };
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_poll_msg(&s->main_ch, s->alloc, 50u, 3000u, &hdr, &body);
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
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->disp_th != nullptr) { WaitForSingleObject(s->disp_th, INFINITE); CloseHandle(s->disp_th); s->disp_th = nullptr; }
    if (s->cur_th != nullptr) { WaitForSingleObject(s->cur_th, INFINITE); CloseHandle(s->cur_th); s->cur_th = nullptr; }
    if (s->inp_th != nullptr) { WaitForSingleObject(s->inp_th, INFINITE); CloseHandle(s->inp_th); s->inp_th = nullptr; }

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
    proven_u8str_view_t password_utf8,
    bool allow_insecure_plaintext,
    rs_win_session_t **out_sess) {
    if (profile == nullptr || out_sess == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_sess = nullptr;
    if (password_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_password)) {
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
    if (password_utf8.size > 0u && password_utf8.ptr != nullptr) {
        memcpy(s->temp_password, password_utf8.ptr, password_utf8.size);
    }
    s->temp_password[password_utf8.size] = '\0';
    s->phase = RS_SESS_CONNECTING;
    wcsncpy(s->status_msg, L"Connecting...", 127u);

    InitializeCriticalSection(&s->state_lock);
    InitializeCriticalSection(&s->display_lock);
    InitializeCriticalSection(&s->cursor_lock);
    InitializeCriticalSection(&s->input_lock);
    s->input_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (s->input_event == nullptr) {
        DeleteCriticalSection(&s->input_lock);
        DeleteCriticalSection(&s->cursor_lock);
        DeleteCriticalSection(&s->display_lock);
        DeleteCriticalSection(&s->state_lock);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        alloc.free_fn(alloc.ctx, s);
        return PROVEN_ERR_NOMEM;
    }

    rs_display_init(&s->disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    rs_cursor_init(&s->cursor, alloc);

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
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->main_th != nullptr) {
        WaitForSingleObject(s->main_th, INFINITE);
        CloseHandle(s->main_th);
        s->main_th = nullptr;
    }

    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->cur_ch);
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);

    rs_cursor_destroy(&s->cursor);
    rs_display_destroy(&s->disp);
    if (s->input_event != nullptr) CloseHandle(s->input_event);
    DeleteCriticalSection(&s->input_lock);
    DeleteCriticalSection(&s->cursor_lock);
    DeleteCriticalSection(&s->display_lock);
    DeleteCriticalSection(&s->state_lock);

    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    proven_allocator_t alloc = s->alloc;
    alloc.free_fn(alloc.ctx, s);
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

bool rs_win_session_paint_surface(rs_win_session_t *s, HDC hdc, RECT dst_rect) {
    if (s == nullptr || hdc == nullptr) return false;
    InterlockedExchange(&s->frame_pending, 0);
    int dst_w = dst_rect.right - dst_rect.left;
    int dst_h = dst_rect.bottom - dst_rect.top;
    if (dst_w <= 0 || dst_h <= 0) return false;

    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (prim == nullptr || prim->pixels == nullptr || prim->width == 0u || prim->height == 0u) {
        LeaveCriticalSection(&s->display_lock);
        return false;
    }

    BITMAPINFO bmi = { 0 };
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)prim->width;
    bmi.bmiHeader.biHeight = -(LONG)prim->height; /* top-down BGRX */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, nullptr);
    StretchDIBits(
        hdc,
        dst_rect.left, dst_rect.top, dst_w, dst_h,
        0, 0, (int)prim->width, (int)prim->height,
        prim->pixels,
        &bmi,
        DIB_RGB_COLORS,
        SRCCOPY);
    LeaveCriticalSection(&s->display_lock);
    return true;
}

bool rs_win_session_get_surface_size(rs_win_session_t *s, uint32_t *out_w, uint32_t *out_h) {
    if (s == nullptr || out_w == nullptr || out_h == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    bool ok = (prim != nullptr && prim->width > 0u && prim->height > 0u);
    if (ok) {
        *out_w = prim->width;
        *out_h = prim->height;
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

bool rs_win_session_sync_cursor(
    rs_win_session_t *s,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible) {
    if (s == nullptr || inout_gen == nullptr || inout_cursor == nullptr || out_visible == nullptr) {
        return false;
    }
    InterlockedExchange(&s->cursor_pending, 0);

    EnterCriticalSection(&s->cursor_lock);
    *out_visible = s->cursor.visible;
    if (s->cursor.generation == *inout_gen) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    *inout_gen = s->cursor.generation;
    bool has_img = s->cursor.has_image && s->cursor.current.bgra != nullptr &&
                   s->cursor.current.width > 0u && s->cursor.current.height > 0u;
    if (!has_img) {
        LeaveCriticalSection(&s->cursor_lock);
        if (*inout_cursor != nullptr) {
            DestroyIcon(*inout_cursor);
            *inout_cursor = nullptr;
        }
        return true;
    }

    uint16_t w = s->cursor.current.width;
    uint16_t h = s->cursor.current.height;
    uint16_t hx = s->cursor.current.hot_x < w ? s->cursor.current.hot_x : (uint16_t)(w - 1u);
    uint16_t hy = s->cursor.current.hot_y < h ? s->cursor.current.hot_y : (uint16_t)(h - 1u);
    size_t px_bytes = s->cursor.current.bgra_size;
    proven_result_mem_mut_t cp = s->alloc.alloc_fn(s->alloc.ctx, px_bytes, 16u);
    if (!proven_is_ok(cp.err)) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    memcpy(cp.value.ptr, s->cursor.current.bgra, px_bytes);
    LeaveCriticalSection(&s->cursor_lock);

    BITMAPV5HEADER bi = { 0 };
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = (LONG)w;
    bi.bV5Height = -(LONG)h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00ff0000u;
    bi.bV5GreenMask = 0x0000ff00u;
    bi.bV5BlueMask = 0x000000ffu;
    bi.bV5AlphaMask = 0xff000000u;

    void *dib_bits = nullptr;
    HDC sdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(
        sdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &dib_bits, nullptr, 0u);
    ReleaseDC(nullptr, sdc);

    HBITMAP mask_bmp = nullptr;
    size_t mask_stride = (size_t)(((w + 15u) / 16u) * 2u);
    proven_result_mem_mut_t mask_mem = s->alloc.alloc_fn(s->alloc.ctx, mask_stride * h, 1u);
    if (proven_is_ok(mask_mem.err)) {
        memset(mask_mem.value.ptr, 0, mask_stride * h);
        mask_bmp = CreateBitmap((int)w, (int)h, 1u, 1u, mask_mem.value.ptr);
        s->alloc.free_fn(s->alloc.ctx, mask_mem.value.ptr);
    }

    if (color_bmp != nullptr && dib_bits != nullptr && mask_bmp != nullptr) {
        memcpy(dib_bits, cp.value.ptr, px_bytes);
        ICONINFO ii = {
            .fIcon = FALSE,
            .xHotspot = hx,
            .yHotspot = hy,
            .hbmMask = mask_bmp,
            .hbmColor = color_bmp,
        };
        HCURSOR new_cur = CreateIconIndirect(&ii);
        if (new_cur != nullptr) {
            if (*inout_cursor != nullptr) DestroyIcon(*inout_cursor);
            *inout_cursor = new_cur;
        }
    }

    if (mask_bmp != nullptr) DeleteObject(mask_bmp);
    if (color_bmp != nullptr) DeleteObject(color_bmp);
    s->alloc.free_fn(s->alloc.ctx, cp.value.ptr);
    return true;
}

bool rs_win_session_is_abs_mouse(rs_win_session_t *s) {
    if (s == nullptr) return true;
    return InterlockedCompareExchange(&s->abs_mouse, 0, 0) != 0;
}

#endif /* _WIN32 */
