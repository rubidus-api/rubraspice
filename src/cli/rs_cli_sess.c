/* SPDX-License-Identifier: MIT */
#include "rs_cli_sess.h"

#include "rs_spice_proto.h"
#include "rs_video.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

enum {
    RS_CLI_AGENT_CLIENT_TOKENS = 32u,      /* chunks the agent may send us before we give some back */
    RS_CLI_DISPLAY_MAX_BYTES = 256u * 1024u * 1024u,
    RS_CLI_MOUSE_MODE_CLIENT = 2u,
};

static void rs_cli_set_err(rs_cli_sess_t *s, const char *what, proven_err_t err) {
    snprintf(s->err, sizeof(s->err), "%s: %s", what, proven_err_message(err));
}

static uint32_t rs_cli_agent_caps(void) {
    return (1u << RS_VD_AGENT_CAP_MOUSE_STATE) | (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG) |
           (1u << RS_VD_AGENT_CAP_REPLY) | (1u << RS_VD_AGENT_CAP_SPARSE_MONITORS_CONFIG) |
           (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG_POSITION) | (1u << RS_VD_AGENT_CAP_FILE_XFER_DISABLED);
}

typedef struct {
    rs_cli_sess_t *s;
    proven_err_t   err;
} rs_cli_chunk_ctx_t;

/* One agent chunk goes out as one AGENT_DATA message and spends one server token. */
static proven_err_t rs_cli_chunk_cb(void *vctx, proven_mem_view_t frame) {
    rs_cli_chunk_ctx_t *c = (rs_cli_chunk_ctx_t *)vctx;
    if (c->s->agent_tokens == 0u) return PROVEN_ERR_AGAIN;
    proven_err_t err = rs_spice_channel_write_msg(
        &c->s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_DATA, frame, proven_net_deadline_in(2000u));
    if (proven_is_ok(err)) --c->s->agent_tokens;
    return err;
}

static proven_err_t rs_cli_agent_send(rs_cli_sess_t *s, uint32_t type, proven_mem_view_t payload) {
    if (!s->agent_connected || !s->agent_started) return PROVEN_ERR_INVALID_STATE;
    rs_cli_chunk_ctx_t ctx = { .s = s };
    return rs_vdagent_chunk_message(type, 0u, payload, rs_cli_chunk_cb, &ctx);
}

static void rs_cli_agent_announce(rs_cli_sess_t *s, bool request) {
    uint8_t buf[8];
    if (proven_is_ok(rs_vdagent_encode_announce_caps(request, rs_cli_agent_caps(), buf))) {
        (void)rs_cli_agent_send(s, RS_VD_AGENT_ANNOUNCE_CAPABILITIES, (proven_mem_view_t){ .ptr = buf, .size = 8u });
    }
}

static void rs_cli_agent_start(rs_cli_sess_t *s) {
    if (!s->agent_connected || s->agent_started) return;
    uint8_t b[4];
    rs_put_u32_le(b, RS_CLI_AGENT_CLIENT_TOKENS);
    if (proven_is_ok(rs_spice_channel_write_msg(&s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_START,
                                                (proven_mem_view_t){ .ptr = b, .size = 4u },
                                                proven_net_deadline_in(2000u)))) {
        s->agent_started = true;
        rs_cli_agent_announce(s, true);
    }
}

static void rs_cli_request_client_mouse(rs_cli_sess_t *s) {
    if (s->abs_mouse || s->mm_requested || (s->supported_mouse_modes & RS_CLI_MOUSE_MODE_CLIENT) == 0u) return;
    uint8_t b[4];
    rs_put_u32_le(b, RS_CLI_MOUSE_MODE_CLIENT);
    if (proven_is_ok(rs_spice_channel_write_msg(&s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
                                                (proven_mem_view_t){ .ptr = b, .size = 4u },
                                                proven_net_deadline_in(2000u)))) {
        s->mm_requested = true;
    }
}

static proven_err_t rs_cli_agent_msg_cb(void *vctx, uint32_t type, uint64_t opaque, proven_mem_view_t payload) {
    (void)opaque;
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    if (type == RS_VD_AGENT_ANNOUNCE_CAPABILITIES) {
        bool request = false;
        uint32_t caps0 = 0u;
        if (proven_is_ok(rs_vdagent_parse_announce_caps(payload, &request, &caps0)) && request) {
            rs_cli_agent_announce(s, false);
        }
    }
    return PROVEN_OK;   /* clipboard, file transfer and replies are not used by the runner */
}

static void rs_cli_agent_reset(rs_cli_sess_t *s, bool connected, uint32_t tokens) {
    s->agent_connected = connected;
    s->agent_started = false;
    s->agent_tokens = tokens;
    s->agent_rx_pending = 0u;
    rs_vdagent_rx_reset(&s->agent_rx);
}

static proven_err_t rs_cli_main_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    switch (type) {
    case RS_SPICE_MSG_MAIN_MOUSE_MODE:
        if (body.size >= 8u) {
            s->supported_mouse_modes = rs_get_u32_le(body.ptr);
            s->abs_mouse = rs_get_u32_le(body.ptr + 4u) == RS_CLI_MOUSE_MODE_CLIENT;
            if (!s->abs_mouse) s->mm_requested = false;   /* ask again once it is allowed */
            rs_cli_request_client_mouse(s);
        }
        break;
    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED:
        rs_cli_agent_reset(s, true, UINT32_MAX);
        rs_cli_agent_start(s);
        break;
    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS:
        rs_cli_agent_reset(s, true, body.size >= 4u ? rs_get_u32_le(body.ptr) : 0u);
        rs_cli_agent_start(s);
        break;
    case RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED:
        rs_cli_agent_reset(s, false, 0u);
        break;
    case RS_SPICE_MSG_MAIN_AGENT_TOKEN:
        if (body.size >= 4u) {
            uint32_t t = rs_get_u32_le(body.ptr);
            s->agent_tokens = (UINT32_MAX - s->agent_tokens >= t) ? s->agent_tokens + t : UINT32_MAX;
        }
        break;
    case RS_SPICE_MSG_MAIN_AGENT_DATA:
        (void)rs_vdagent_rx_feed(&s->agent_rx, body, rs_cli_agent_msg_cb, s);
        ++s->agent_rx_pending;
        break;
    default:
        break;
    }
    return PROVEN_OK;
}

static proven_err_t rs_cli_disp_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    proven_err_t err = rs_display_handle_msg(&s->disp, type, body);
    if (err == PROVEN_ERR_UNSUPPORTED) {   /* a JPEG image without a decoder: that area stays stale */
        ++s->images_skipped;
        return PROVEN_OK;
    }
    return err;
}

static proven_err_t rs_cli_inp_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    return rs_inputs_handle_msg(&s->inputs, type, body);
}

/* Reads at most `burst` messages from one channel. */
static bool rs_cli_poll_ch(rs_cli_sess_t *s, rs_spice_channel_t *ch, uint32_t wait_ms, int burst,
                           rs_spice_submsg_cb_t cb, const char *name) {
    for (int i = 0; i < burst; ++i) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body = { 0 };
        proven_err_t err = rs_spice_channel_poll_msg(ch, s->alloc, i == 0 ? wait_ms : 0u, 5000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) return true;
        if (!proven_is_ok(err)) {
            rs_cli_set_err(s, name, err);
            return false;
        }
        err = rs_spice_channel_dispatch_msg(ch, &hdr, proven_mem_view_from_owned(body),
                                            proven_net_deadline_in(2000u), cb, s);
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            rs_cli_set_err(s, name, err);
            return false;
        }
    }
    return true;
}

bool rs_cli_pump(rs_cli_sess_t *s, uint32_t wait_ms) {
    if (s == nullptr || !s->up) return false;
    bool ok = rs_cli_poll_ch(s, &s->disp_ch, wait_ms, 64, rs_cli_disp_cb, "display") &&
              rs_cli_poll_ch(s, &s->inp_ch, 0u, 16, rs_cli_inp_cb, "inputs") &&
              rs_cli_poll_ch(s, &s->main_ch, 0u, 16, rs_cli_main_cb, "main");
    if (ok && s->agent_started && s->agent_rx_pending >= RS_CLI_AGENT_CLIENT_TOKENS / 2u) {
        uint8_t b[4];
        rs_put_u32_le(b, s->agent_rx_pending);
        if (proven_is_ok(rs_spice_channel_write_msg(&s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_TOKEN,
                                                    (proven_mem_view_t){ .ptr = b, .size = 4u },
                                                    proven_net_deadline_in(2000u)))) {
            s->agent_rx_pending = 0u;
        }
    }
    if (!ok) s->up = false;
    return ok;
}

int rs_cli_connect(rs_cli_sess_t *s, proven_allocator_t alloc, const rs_cli_conn_opts_t *o) {
    memset(s, 0, sizeof(*s));
    s->alloc = alloc;
    rs_display_init(&s->disp, alloc, RS_CLI_DISPLAY_MAX_BYTES);
    if (o->ffmpeg != nullptr) rs_ffmpeg_attach(o->ffmpeg, &s->disp);
    rs_inputs_state_init(&s->inputs);
    rs_input_tracker_init(&s->trk);
    rs_vdagent_rx_init(&s->agent_rx, alloc, 1024u * 1024u);

    uint32_t tmo = o->timeout_ms != 0u ? o->timeout_ms : 10000u;
    rs_spice_connect_options_t opt = {
        .host = o->host,
        .port = o->port,
        .password = o->password,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_caps = (1u << RS_SPICE_MAIN_CAP_AGENT_CONNECTED_TOKENS),
        .timeout_ms = tmo,
        .use_tls = o->use_tls,
        .allow_insecure_plaintext = !o->use_tls,
        .ca_pem = o->ca_pem,
    };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
    proven_err_t err = rs_spice_channel_connect(alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        if (lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED) {
            snprintf(s->err, sizeof(s->err), "the server refused the password");
        } else if (lerr != RS_SPICE_LINK_ERR_OK && lerr != RS_SPICE_LINK_ERR_ERROR) {
            snprintf(s->err, sizeof(s->err), "the server answered %s", rs_spice_link_err_name(lerr));
        } else {
            rs_cli_set_err(s, "cannot connect", err);
        }
        return 3;
    }

    rs_spice_main_init_t minit = { 0 };
    proven_net_deadline_t dl = proven_net_deadline_in(tmo);
    for (int step = 0; step < 32 && minit.session_id == 0u; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body = { 0 };
        err = rs_spice_channel_read_msg(&s->main_ch, alloc, dl, &hdr, &body);
        if (!proven_is_ok(err)) break;
        bool handled = false;
        err = rs_spice_channel_handle_common(&s->main_ch, &hdr, proven_mem_view_from_owned(body), dl, &handled);
        if (proven_is_ok(err) && !handled && hdr.type == RS_SPICE_MSG_MAIN_INIT) {
            err = rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit);
        }
        if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) break;
    }
    if (!proven_is_ok(err) || minit.session_id == 0u) {
        rs_cli_set_err(s, "main init", proven_is_ok(err) ? PROVEN_ERR_TIMEOUT : err);
        return 3;
    }
    s->supported_mouse_modes = minit.supported_mouse_modes;
    s->abs_mouse = minit.current_mouse_mode == RS_CLI_MOUSE_MODE_CLIENT;
    s->up = true;
    rs_cli_request_client_mouse(s);
    if (minit.agent_connected != 0u) {
        rs_cli_agent_reset(s, true, minit.agent_tokens);
        rs_cli_agent_start(s);
    }
    if (!proven_is_ok(err = rs_spice_main_send_attach_channels(&s->main_ch, proven_net_deadline_in(tmo)))) {
        rs_cli_set_err(s, "attach channels", err);
        return 3;
    }

    rs_spice_connect_options_t od = opt;
    od.connection_id = minit.session_id;
    od.channel_type = RS_SPICE_CH_DISPLAY;
    od.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_LZ4_COMPRESSION) | (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION);
    uint32_t vmask = rs_ffmpeg_video_mask(o->ffmpeg);
    if (vmask != 0u) od.channel_caps |= rs_video_display_caps(vmask);   /* every stream codec FFmpeg decodes */
    if (!proven_is_ok(err = rs_spice_channel_connect(alloc, &od, &s->disp_ch, &lerr))) {
        rs_cli_set_err(s, "display channel", err);
        return 3;
    }
    rs_spice_connect_options_t oi = opt;
    oi.connection_id = minit.session_id;
    oi.channel_type = RS_SPICE_CH_INPUTS;
    oi.channel_caps = 0u;
    if (!proven_is_ok(err = rs_spice_channel_connect(alloc, &oi, &s->inp_ch, &lerr))) {
        rs_cli_set_err(s, "inputs channel", err);
        return 3;
    }
    dl = proven_net_deadline_in(tmo);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        /* LZ: lossless, so a shot shows the guest's exact pixels */
        (void)rs_spice_display_send_preferred_compression(&s->disp_ch, RS_SPICE_IMAGE_COMPRESSION_LZ, dl);
    }
    if (vmask != 0u && (s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE)) != 0u) {
        uint8_t pref[RS_VIDEO_PREF_MAX];
        size_t n = rs_video_preference(vmask, 0u, pref, RS_VIDEO_PREF_MAX);
        if (n > 0u) (void)rs_spice_display_send_preferred_video_codecs(&s->disp_ch, pref, n, dl);
    }
    if (!proven_is_ok(err = rs_spice_display_send_init(&s->disp_ch, 0u, RS_DISPLAY_PIXMAP_CACHE_PIXELS, 0u,
                                                       RS_DISPLAY_GLZ_WINDOW_PIXELS, dl))) {
        rs_cli_set_err(s, "display init", err);
        return 3;
    }
    return 0;
}

void rs_cli_close(rs_cli_sess_t *s) {
    if (s == nullptr) return;
    if (s->up) rs_cli_release_all(s);
    s->up = false;
    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);
    rs_vdagent_rx_destroy(&s->agent_rx);
    rs_display_destroy(&s->disp);
}

const rs_surface_t *rs_cli_screen(const rs_cli_sess_t *s) {
    if (s == nullptr) return nullptr;
    const rs_surface_t *p = rs_display_primary(&s->disp);
    return (p != nullptr && p->pixels != nullptr && p->width > 0u && p->height > 0u) ? p : nullptr;
}

static bool rs_cli_check(rs_cli_sess_t *s, proven_err_t err, const char *what) {
    if (proven_is_ok(err)) return true;
    rs_cli_set_err(s, what, err);
    s->up = false;
    return false;
}

bool rs_cli_key(rs_cli_sess_t *s, uint32_t scancode, bool down) {
    if (s == nullptr || !s->up) return false;
    rs_input_tracker_on_key(&s->trk, scancode, down);
    proven_net_deadline_t dl = proven_net_deadline_in(2000u);
    return rs_cli_check(s, down ? rs_inputs_send_key_down(&s->inp_ch, scancode, dl)
                                : rs_inputs_send_key_up(&s->inp_ch, scancode, dl), "key");
}

bool rs_cli_mouse_pos(rs_cli_sess_t *s, uint32_t x, uint32_t y) {
    if (s == nullptr || !s->up) return false;
    /* No more than a few positions unacknowledged, as the viewer does. */
    for (int i = 0; i < 200 && s->inputs.motions_in_flight >= 8u; ++i) {
        if (!rs_cli_pump(s, 5u)) return false;
    }
    proven_err_t err = rs_inputs_send_mouse_position(&s->inp_ch, x, y, s->trk.mouse_buttons_mask, 0u,
                                                     proven_net_deadline_in(2000u));
    if (proven_is_ok(err)) ++s->inputs.motions_in_flight;
    return rs_cli_check(s, err, "mouse");
}

bool rs_cli_mouse_button(rs_cli_sess_t *s, uint8_t button, bool down) {
    if (s == nullptr || !s->up) return false;
    rs_input_tracker_on_mouse_button(&s->trk, button, down);
    proven_net_deadline_t dl = proven_net_deadline_in(2000u);
    return rs_cli_check(s, down ? rs_inputs_send_mouse_press(&s->inp_ch, button, s->trk.mouse_buttons_mask, dl)
                                : rs_inputs_send_mouse_release(&s->inp_ch, button, s->trk.mouse_buttons_mask, dl),
                        "mouse button");
}

void rs_cli_release_all(rs_cli_sess_t *s) {
    if (s == nullptr || !s->up) return;
    (void)rs_input_tracker_release_all(&s->trk, &s->inp_ch, proven_net_deadline_in(2000u));
}

bool rs_cli_resolution(rs_cli_sess_t *s, uint32_t w, uint32_t h) {
    if (s == nullptr || !s->up || !s->agent_started) return false;
    uint8_t buf[28];
    if (!proven_is_ok(rs_vdagent_encode_monitors_config(w, h, 32u, 0, 0, buf))) return false;
    return proven_is_ok(rs_cli_agent_send(s, RS_VD_AGENT_MONITORS_CONFIG, (proven_mem_view_t){ .ptr = buf, .size = 28u }));
}
