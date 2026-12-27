/* SPDX-License-Identifier: MIT */
#ifdef _WIN32
#include <winsock2.h>
#include <mstcpip.h>
#endif

#include "rs_cli_sess.h"

#include "rs_spice_proto.h"
#include "rs_video.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#endif

enum {
    RS_CLI_AGENT_CLIENT_TOKENS = 32u,      /* chunks the agent may send us before we give some back */
    RS_CLI_DISPLAY_MAX_BYTES = 256u * 1024u * 1024u,
    RS_CLI_AGENT_TX_MAX = 24u * 1024u * 1024u,
};

struct rs_cli_chunk {
    rs_cli_chunk_t *next;
    size_t          size;
    uint8_t         data[];
};

static void rs_cli_set_err(rs_cli_sess_t *s, const char *what, proven_err_t err) {
    snprintf(s->err, sizeof(s->err), "%s: %s", what, proven_err_message(err));
}

static uint32_t rs_cli_agent_caps(void) {
    return (1u << RS_VD_AGENT_CAP_MOUSE_STATE) | (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG) |
           (1u << RS_VD_AGENT_CAP_REPLY) | (1u << RS_VD_AGENT_CAP_SPARSE_MONITORS_CONFIG) |
           (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG_POSITION) | (1u << RS_VD_AGENT_CAP_CLIPBOARD_BY_DEMAND) |
           (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
}

static void rs_cli_agent_drop_tx(rs_cli_sess_t *s) {
    for (rs_cli_chunk_t *c = s->tx_head; c != nullptr;) {
        rs_cli_chunk_t *next = c->next;
        proven_mem_wipe((proven_mem_mut_t){ .ptr = c->data, .size = c->size });
        s->alloc.free_fn(s->alloc.ctx, c);
        c = next;
    }
    s->tx_head = s->tx_tail = nullptr;
    s->tx_bytes = 0u;
}

/* One agent chunk goes out as one AGENT_DATA message and spends one server token. */
static bool rs_cli_agent_flush(rs_cli_sess_t *s) {
    while (s->tx_head != nullptr && s->agent_tokens > 0u) {
        rs_cli_chunk_t *c = s->tx_head;
        proven_err_t err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_DATA, (proven_mem_view_t){ .ptr = c->data, .size = c->size },
            proven_net_deadline_in(5000u));
        if (!proven_is_ok(err)) { rs_cli_set_err(s, "main", err); s->up = false; return false; }
        --s->agent_tokens;
        s->tx_head = c->next;
        if (s->tx_head == nullptr) s->tx_tail = nullptr;
        s->tx_bytes -= c->size;
        proven_mem_wipe((proven_mem_mut_t){ .ptr = c->data, .size = c->size });
        s->alloc.free_fn(s->alloc.ctx, c);
    }
    return true;
}

static proven_err_t rs_cli_chunk_cb(void *vctx, proven_mem_view_t frame) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    proven_result_mem_mut_t r = s->alloc.alloc_fn(s->alloc.ctx, sizeof(rs_cli_chunk_t) + frame.size,
                                                  alignof(rs_cli_chunk_t));
    if (!proven_is_ok(r.err)) return r.err;
    rs_cli_chunk_t *c = (rs_cli_chunk_t *)(void *)r.value.ptr;
    c->next = nullptr;
    c->size = frame.size;
    memcpy(c->data, frame.ptr, frame.size);
    if (s->tx_tail != nullptr) s->tx_tail->next = c;
    else s->tx_head = c;
    s->tx_tail = c;
    s->tx_bytes += c->size;
    return PROVEN_OK;
}

/* Queues a message whole; what the tokens allow goes out at once, the rest as rs_cli_pump gets more. */
static proven_err_t rs_cli_agent_send(rs_cli_sess_t *s, uint32_t type, proven_mem_view_t payload) {
    if (!s->agent_connected || !s->agent_started) return PROVEN_ERR_INVALID_STATE;
    if (s->tx_bytes + payload.size > RS_CLI_AGENT_TX_MAX) return PROVEN_ERR_AGAIN;
    proven_err_t err = rs_vdagent_chunk_message(type, 0u, payload, rs_cli_chunk_cb, s);
    if (!proven_is_ok(err)) {   /* out of memory in the middle: the stream cannot go on */
        rs_cli_set_err(s, "agent", err);
        s->up = false;
        return err;
    }
    return rs_cli_agent_flush(s) ? PROVEN_OK : PROVEN_ERR_IO;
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
    uint32_t cur = s->abs_mouse ? RS_SPICE_MOUSE_MODE_CLIENT : RS_SPICE_MOUSE_MODE_SERVER;
    if (!rs_inputs_should_request_client_mouse(s->supported_mouse_modes, cur, &s->mm_requested)) return;
    uint8_t b[2];
    rs_inputs_encode_mouse_mode_request(RS_SPICE_MOUSE_MODE_CLIENT, b);
    if (!proven_is_ok(rs_spice_channel_write_msg(&s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
                                                 (proven_mem_view_t){ .ptr = b, .size = sizeof(b) },
                                                 proven_net_deadline_in(2000u)))) {
        s->mm_requested = false;
    }
}

static bool rs_cli_agent_cap(const rs_cli_sess_t *s, uint32_t cap) {
    return rs_vdagent_caps_has(s->agent_caps, 2u, cap);
}

static void rs_cli_str_drop(rs_cli_sess_t *s, proven_u8str_t *t) {
    proven_u8str_view_t v = proven_u8str_as_view(t);
    if (v.size > 0u) proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)(uintptr_t)v.ptr, .size = v.size });
    if (v.ptr != nullptr) proven_u8str_destroy(s->alloc, t);
    *t = (proven_u8str_t){ 0 };
}

/* The guest pastes: it wants what clip-set offered. */
static void rs_cli_clip_answer(rs_cli_sess_t *s, uint8_t sel, uint32_t type) {
    bool has_sel = rs_cli_agent_cap(s, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
    proven_u8str_t text = { 0 };
    bool ok = s->clip_offered && sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD &&
              type == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT &&
              proven_is_ok(rs_vdagent_normalize_line_endings(
                  s->alloc, proven_u8str_as_view(&s->clip_out),
                  rs_cli_agent_cap(s, RS_VD_AGENT_CAP_GUEST_LINEEND_CRLF), &text));
    proven_u8str_view_t v = ok ? proven_u8str_as_view(&text) : (proven_u8str_view_t){ 0 };
    proven_mem_t msg = { 0 };
    if (proven_is_ok(rs_vdagent_encode_clipboard_data(
            has_sel, sel, ok ? RS_VD_AGENT_CLIPBOARD_UTF8_TEXT : RS_VD_AGENT_CLIPBOARD_NONE,
            (proven_mem_view_t){ .ptr = v.ptr, .size = v.size }, s->alloc, &msg))) {
        (void)rs_cli_agent_send(s, RS_VD_AGENT_CLIPBOARD, proven_mem_view_from_owned(msg));
        proven_mem_wipe((proven_mem_mut_t){ .ptr = msg.ptr, .size = msg.size });
        s->alloc.free_fn(s->alloc.ctx, msg.ptr);
    }
    if (ok) rs_cli_str_drop(s, &text);
}

static void rs_cli_clip_receive(rs_cli_sess_t *s, uint32_t type, proven_mem_view_t data) {
    s->clip_asked = false;
    while (data.size > 0u && data.ptr[data.size - 1u] == 0u) --data.size;   /* some agents end it with a NUL */
    proven_u8str_view_t v = { .ptr = data.ptr, .size = data.size };
    rs_cli_str_drop(s, &s->clip_in);
    if (type == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT && proven_is_ok(proven_utf8_validate(v, nullptr)) &&
        proven_is_ok(rs_vdagent_normalize_line_endings(s->alloc, v, false, &s->clip_in))) {
        s->clip_in_ready = true;
    } else {
        s->clip_refused = true;
    }
}

static proven_err_t rs_cli_agent_msg_cb(void *vctx, uint32_t type, uint64_t opaque, proven_mem_view_t payload) {
    (void)opaque;
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    bool has_sel = rs_cli_agent_cap(s, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
    uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    switch (type) {
    case RS_VD_AGENT_ANNOUNCE_CAPABILITIES: {
        bool request = false;
        size_t words = 0u;
        uint32_t caps[2] = { 0 };
        if (proven_is_ok(rs_vdagent_parse_announce_caps_ex(payload, &request, caps, 2u, &words))) {
            memcpy(s->agent_caps, caps, sizeof(caps));
            s->agent_caps_known = true;
            if (request) rs_cli_agent_announce(s, false);
        }
        break;
    }
    case RS_VD_AGENT_CLIPBOARD_GRAB: {
        bool text = false;
        if (proven_is_ok(rs_vdagent_clipboard_grab_has_type(has_sel, payload, &sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                                                            &text)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
            s->clip_offered = false;   /* the guest owns the clipboard now */
            s->clip_guest_new = text;
        }
        break;
    }
    case RS_VD_AGENT_CLIPBOARD_REQUEST: {
        uint32_t want = 0u;
        if (proven_is_ok(rs_vdagent_parse_clipboard_request(has_sel, payload, &sel, &want))) {
            rs_cli_clip_answer(s, sel, want);
        }
        break;
    }
    case RS_VD_AGENT_CLIPBOARD: {
        uint32_t ctype = 0u;
        proven_mem_view_t data = { 0 };
        if (s->clip_asked && proven_is_ok(rs_vdagent_parse_clipboard_data(has_sel, payload, &sel, &ctype, &data)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
            rs_cli_clip_receive(s, ctype, data);
        }
        break;
    }
    case RS_VD_AGENT_FILE_XFER_STATUS: {
        uint32_t id = 0u, st = 0u;
        if (payload.size >= 8u && proven_is_ok(rs_vdagent_parse_file_xfer_status(
                (proven_mem_view_t){ .ptr = payload.ptr, .size = 8u }, &id, &st)) && id == s->xfer_id && id != 0u) {
            s->xfer_status = st;
        }
        break;
    }
    default:
        break;
    }
    return PROVEN_OK;
}

static void rs_cli_agent_reset(rs_cli_sess_t *s, bool connected, uint32_t tokens) {
    s->agent_connected = connected;
    s->agent_started = false;
    s->agent_tokens = tokens;
    s->agent_rx_pending = 0u;
    s->agent_caps_known = false;
    s->agent_caps[0] = s->agent_caps[1] = 0u;
    s->clip_offered = false;
    s->clip_guest_new = false;
    if (s->clip_asked) s->clip_refused = true;
    s->clip_asked = false;
    if (s->xfer_id != 0u) s->xfer_status = RS_VD_AGENT_FILE_XFER_STATUS_VDAGENT_NOT_CONNECTED;
    rs_cli_agent_drop_tx(s);
    rs_vdagent_rx_reset(&s->agent_rx);
}

static proven_err_t rs_cli_main_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    switch (type) {
    case RS_SPICE_MSG_MAIN_MOUSE_MODE: {
        uint32_t cur = 0u;
        if (proven_is_ok(rs_inputs_parse_mouse_mode(body, &s->supported_mouse_modes, &cur))) {
            s->abs_mouse = cur == RS_SPICE_MOUSE_MODE_CLIENT;
            rs_cli_request_client_mouse(s);
        }
        break;
    }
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
    case RS_SPICE_MSG_MAIN_CHANNELS_LIST: {
        rs_spice_channel_id_t list[64];
        size_t n = 0u;
        if (proven_is_ok(rs_spice_parse_channels_list(body, list, 64u, &n))) {
            s->have_channels = true;
            s->channel_mask = rs_spice_channel_type_mask(list, n < 64u ? n : 64u);
        }
        break;
    }
    default:
        break;
    }
    return PROVEN_OK;
}

static proven_err_t rs_cli_disp_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    if (s->video_pref_due != 0u && rs_video_may_send_preference(type)) {
        uint8_t pref[RS_VIDEO_PREF_MAX];
        size_t n = rs_video_preference(s->video_pref_due, 0u, pref, RS_VIDEO_PREF_MAX);
        s->video_pref_due = 0u;
        if (n > 0u) {
            proven_err_t perr =
                rs_spice_display_send_preferred_video_codecs(&s->disp_ch, pref, n, proven_net_deadline_in(2000u));
            if (!proven_is_ok(perr)) return perr;   /* part of it may be sent: the stream is no longer in step */
        }
    }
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

static void rs_cli_sound_data(void *vctx, uint32_t time_ms, uint16_t mode, proven_mem_view_t payload) {
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    (void)time_ms;
    static int16_t pcm[RS_OPUS_MAX_FRAMES * RS_AUDIO_MAX_CHANNELS];   /* one thread, one session */
    if (!s->pb.started) return;
    if (mode == RS_SPICE_AUDIO_DATA_MODE_OPUS) {
        size_t n = rs_opus_decode(&s->pb_opus, s->alloc, s->pb.frequency, s->pb.channels, payload, pcm);
        if (n == 0u) { ++s->pb_undecoded; return; }
        s->pb.frames_rx += n;
        payload = (proven_mem_view_t){ .ptr = (const proven_byte_t *)pcm, .size = n * s->pb.channels * sizeof(pcm[0]) };
    } else if (mode != RS_SPICE_AUDIO_DATA_MODE_RAW) return;
    if (s->sound_fn != nullptr) s->sound_fn(s->sound_ctx, payload);
    if (s->rec_sound_fn != nullptr) s->rec_sound_fn(s->rec_ctx, payload);
}

static proven_err_t rs_cli_sound_cb(void *vctx, uint16_t type, proven_mem_view_t body) {
    static const rs_audio_playback_cbs_t cbs = { .on_data = rs_cli_sound_data };
    rs_cli_sess_t *s = (rs_cli_sess_t *)vctx;
    return rs_audio_playback_handle_msg(&s->pb, type, body, &cbs, s);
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
              rs_cli_poll_ch(s, &s->main_ch, 0u, 16, rs_cli_main_cb, "main") && s->up && rs_cli_agent_flush(s);
    if (ok && s->pb_up && !rs_cli_poll_ch(s, &s->pb_ch, 0u, 64, rs_cli_sound_cb, "sound")) {
        /* No sound any more, but the session goes on. */
        snprintf(s->pb_why, sizeof(s->pb_why), "the sound channel ended: %.120s", s->err);
        s->err[0] = '\0';
        s->pb_up = false;
        s->pb.started = false;
        rs_spice_channel_close(&s->pb_ch);
    }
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
    if (ok && s->rec_tick_fn != nullptr) s->rec_tick_fn(s->rec_ctx);
    return ok;
}

/* A NAT or firewall forgets a silent connection; a WebSocket has its own pings. */
static void rs_cli_keepalive(const rs_spice_channel_t *ch) {
#ifndef _WIN32
    if (!proven_net_conn_is_open(&ch->tcp)) return;
    int fd = (int)ch->tcp.internal.handle, on = 1, idle = 60, every = 10;
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
#ifdef TCP_KEEPIDLE
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof(every));
#endif
#else
    proven_net_handle_t h = proven_net_conn_handle(&ch->tcp);
    if (!h.valid) return;
    struct tcp_keepalive ka = { .onoff = 1u, .keepalivetime = 60000u, .keepaliveinterval = 10000u };
    DWORD got = 0u;
    (void)WSAIoctl((SOCKET)h.raw, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), nullptr, 0u, &got, nullptr, nullptr);
#endif
}

/* Sound is optional: without it the session is as good as before. */
static void rs_cli_open_sound(rs_cli_sess_t *s, const rs_spice_connect_options_t *base, bool opus) {
    rs_audio_playback_init(&s->pb);
    uint64_t until = (uint64_t)(proven_time_monotonic_now() / 1000000LL) + 1000u;
    while (s->up && !s->have_channels && (uint64_t)(proven_time_monotonic_now() / 1000000LL) < until) {
        if (!rs_cli_poll_ch(s, &s->main_ch, 20u, 16, rs_cli_main_cb, "main")) { s->up = false; return; }
    }
    if (!rs_spice_channel_offered(s->have_channels, s->channel_mask, RS_SPICE_CH_PLAYBACK)) {
        snprintf(s->pb_why, sizeof(s->pb_why), "the VM has no SPICE sound device");
        return;
    }
    rs_spice_connect_options_t o = *base;
    o.channel_type = RS_SPICE_CH_PLAYBACK;
    o.channel_caps = (1u << RS_SPICE_PLAYBACK_CAP_VOLUME) | (opus ? 1u << RS_SPICE_PLAYBACK_CAP_OPUS : 0u);
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
    proven_err_t err = rs_spice_channel_connect(s->alloc, &o, &s->pb_ch, &lerr);
    s->pb_up = proven_is_ok(err);
    if (s->pb_up) rs_cli_keepalive(&s->pb_ch);
    else snprintf(s->pb_why, sizeof(s->pb_why), "the sound channel did not open: %s", proven_err_message(err));
}

int rs_cli_connect(rs_cli_sess_t *s, proven_allocator_t alloc, const rs_cli_conn_opts_t *o) {
    memset(s, 0, sizeof(*s));
    s->alloc = alloc;
    rs_display_init(&s->disp, alloc, RS_CLI_DISPLAY_MAX_BYTES);
    if (o->dec_attach != nullptr) o->dec_attach(o->dec, &s->disp);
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
    s->xfer_status = RS_CLI_XFER_NONE;
    if (o->ws_url.size > 0u) {
        proven_err_t werr = rs_ws_init(&s->ws, alloc, o->ws_url, o->ca_pem, tmo);
        if (!proven_is_ok(werr)) { rs_cli_set_err(s, "WebSocket", werr); return 3; }
        opt.host = PROVEN_LIT("websocket");   /* the URL says where; TLS, if any, is under the WebSocket */
        opt.port = 1u;
        opt.use_tls = false;
        opt.allow_insecure_plaintext = true;
        opt.ca_pem = (proven_mem_view_t){ 0 };
        opt.dial = rs_ws_dial;
        opt.dial_ctx = &s->ws;
    }
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
    proven_err_t err = rs_spice_channel_connect(alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        if (lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED) {
            snprintf(s->err, sizeof(s->err), "the server refused the password");
        } else if (lerr != RS_SPICE_LINK_ERR_OK && lerr != RS_SPICE_LINK_ERR_ERROR) {
            snprintf(s->err, sizeof(s->err), "the server answered %s", rs_spice_link_err_name(lerr));
        } else if (s->ws.http_status != 0u && s->ws.http_status != 101u) {
            snprintf(s->err, sizeof(s->err), "no WebSocket at that URL: the server answered HTTP %u",
                     (unsigned)s->ws.http_status);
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
    s->abs_mouse = minit.current_mouse_mode == RS_SPICE_MOUSE_MODE_CLIENT;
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
    if (o->video_mask != 0u) od.channel_caps |= rs_video_display_caps(o->video_mask);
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
        err = rs_spice_display_send_preferred_compression(&s->disp_ch, RS_SPICE_IMAGE_COMPRESSION_LZ, dl);
        if (!proven_is_ok(err)) {
            rs_cli_set_err(s, "display setup", err);
            return 3;
        }
    }
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE)) != 0u) {
        s->video_pref_due = o->video_mask;   /* sent by rs_cli_disp_cb */
    }
    if (!proven_is_ok(err = rs_spice_display_send_init(&s->disp_ch, 0u, RS_DISPLAY_PIXMAP_CACHE_PIXELS, 0u,
                                                       RS_DISPLAY_GLZ_WINDOW_PIXELS, dl))) {
        rs_cli_set_err(s, "display init", err);
        return 3;
    }
    rs_cli_keepalive(&s->main_ch);
    rs_cli_keepalive(&s->disp_ch);
    rs_cli_keepalive(&s->inp_ch);
    oi.channel_caps = 0u;
    rs_cli_open_sound(s, &oi, o->opus);
    return s->up ? 0 : 3;
}

void rs_cli_close(rs_cli_sess_t *s) {
    if (s == nullptr) return;
    if (s->up) rs_cli_release_all(s);
    s->up = false;
    rs_cli_agent_drop_tx(s);
    rs_cli_str_drop(s, &s->clip_out);
    rs_cli_str_drop(s, &s->clip_in);
    s->pb_up = false;
    rs_opus_close(&s->pb_opus);
    rs_spice_channel_close(&s->pb_ch);
    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);
    rs_ws_destroy(&s->ws);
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

bool rs_cli_agent_ready(const rs_cli_sess_t *s) {
    return s != nullptr && s->up && s->agent_started && s->agent_caps_known;
}

bool rs_cli_clip_set(rs_cli_sess_t *s, proven_u8str_view_t text) {
    if (!rs_cli_agent_ready(s)) return false;
    proven_result_u8str_t r = proven_u8str_create_from_view(s->alloc, text);
    if (!proven_is_ok(r.err)) return false;
    rs_cli_str_drop(s, &s->clip_out);
    s->clip_out = r.value;
    uint8_t buf[16];
    size_t len = 0u;
    const uint32_t types[1] = { RS_VD_AGENT_CLIPBOARD_UTF8_TEXT };
    s->clip_offered = proven_is_ok(rs_vdagent_encode_clipboard_grab(
                          rs_cli_agent_cap(s, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION),
                          RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD, types, 1u, buf, sizeof(buf), &len)) &&
                      proven_is_ok(rs_cli_agent_send(s, RS_VD_AGENT_CLIPBOARD_GRAB,
                                                     (proven_mem_view_t){ .ptr = buf, .size = len }));
    if (s->clip_offered) s->clip_guest_new = false;
    return s->clip_offered;
}

bool rs_cli_clip_request(rs_cli_sess_t *s) {
    if (!rs_cli_agent_ready(s)) return false;
    uint8_t buf[8];
    size_t len = 0u;
    s->clip_guest_new = false;
    s->clip_in_ready = false;
    s->clip_refused = false;
    s->clip_asked = proven_is_ok(rs_vdagent_encode_clipboard_request(
                        rs_cli_agent_cap(s, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION),
                        RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                        buf, sizeof(buf), &len)) &&
                    proven_is_ok(rs_cli_agent_send(s, RS_VD_AGENT_CLIPBOARD_REQUEST,
                                                   (proven_mem_view_t){ .ptr = buf, .size = len }));
    return s->clip_asked;
}

bool rs_cli_upload_begin(rs_cli_sess_t *s, const char *name, uint64_t size) {
    if (!rs_cli_agent_ready(s)) return false;
    uint8_t buf[1024];
    size_t len = 0u;
    if (++s->xfer_id == 0u) s->xfer_id = 1u;
    s->xfer_status = RS_CLI_XFER_NONE;
    return proven_is_ok(rs_vdagent_encode_file_xfer_start(s->xfer_id, name, size, buf, sizeof(buf), &len)) &&
           proven_is_ok(rs_cli_agent_send(s, RS_VD_AGENT_FILE_XFER_START,
                                          (proven_mem_view_t){ .ptr = buf, .size = len }));
}

bool rs_cli_upload_data(rs_cli_sess_t *s, proven_mem_view_t data) {
    proven_mem_t msg = { 0 };
    if (!rs_cli_agent_ready(s) || !proven_is_ok(rs_vdagent_encode_file_xfer_data(s->xfer_id, data, s->alloc, &msg))) {
        return false;
    }
    bool ok = proven_is_ok(rs_cli_agent_send(s, RS_VD_AGENT_FILE_XFER_DATA, proven_mem_view_from_owned(msg)));
    s->alloc.free_fn(s->alloc.ctx, msg.ptr);
    return ok;
}

void rs_cli_upload_cancel(rs_cli_sess_t *s) {
    uint8_t buf[8];
    if (rs_cli_agent_ready(s) && proven_is_ok(rs_vdagent_encode_file_xfer_status(
            s->xfer_id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED, buf))) {
        (void)rs_cli_agent_send(s, RS_VD_AGENT_FILE_XFER_STATUS, (proven_mem_view_t){ .ptr = buf, .size = 8u });
    }
    s->xfer_id = s->xfer_id == UINT32_MAX ? 1u : s->xfer_id + 1u;   /* a late answer is not the next file's */
}
