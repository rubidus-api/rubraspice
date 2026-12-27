/* SPDX-License-Identifier: MIT */
/* The runner's session (src/cli/rs_cli_sess.c) over real WebSockets on the loopback, ws and wss, against
 * a mock SPICE server whose guest agent grants one token at a time; URL rules; the WAV timeline. */
#include "test_ws.h"
#include "test_opus_samples.h"

#include "rs_video.h"
#include "rs_wav.h"
#include "rs_wire.h"
#include "rs_ws.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WT_ASSERT(expr)                                                     \
    do {                                                                    \
        if (!(expr)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            return 1;                                                       \
        }                                                                   \
    } while (0)

static int test_ws_url(void) {
    static const char *const good[] = { "ws://h", "ws://h:5959", "WS://10.0.0.2:80/a/b?token=x", "wss://h/", "ws://[::1]:9/p" };
    static const char *const bad[] = { "", "h:1", "http://h/", "ws://", "ws://u:p@h/", "ws://u@h/", "ws://h/#f",
                                       "ws://h/a b", "ws://h:0/", "ws://h:99999/", "ws://h/\r\nX: y", "wss//h" };
    for (size_t i = 0u; i < sizeof(good) / sizeof(good[0]); ++i) {
        bool tls = false;
        WT_ASSERT(rs_ws_url_ok(proven_u8str_view_from_cstr(good[i]), &tls));
        WT_ASSERT(tls == (strncmp(good[i], "wss", 3u) == 0));
    }
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        WT_ASSERT(!rs_ws_url_ok(proven_u8str_view_from_cstr(bad[i]), nullptr));
    }
    return 0;
}

static int test_wav(void) {
    uint8_t h[RS_WAV_HEADER_SIZE];
    WT_ASSERT(rs_wav_header(44100u, 2u, 1000u, h));
    WT_ASSERT(memcmp(h, "RIFF", 4u) == 0 && memcmp(h + 8, "WAVEfmt ", 8u) == 0 && memcmp(h + 36, "data", 4u) == 0);
    WT_ASSERT(rs_get_u32_le(h + 4) == 4036u && rs_get_u32_le(h + 40) == 4000u);
    WT_ASSERT(rs_get_u16_le(h + 22) == 2u && rs_get_u32_le(h + 24) == 44100u && rs_get_u32_le(h + 28) == 176400u);
    WT_ASSERT(!rs_wav_header(0u, 2u, 1u, h) && !rs_wav_header(48000u, 2u, UINT32_MAX / 4u, h));

    const uint8_t pcm[] = { 0x01, 0x00, 0x00, 0x80, 0xff, 0x7f, 0x55 };   /* 1, -32768, 32767, a cut sample */
    WT_ASSERT(rs_wav_peak(pcm, sizeof(pcm)) == 32768u && rs_wav_peak(pcm, 2u) == 1u && rs_wav_peak(nullptr, 0u) == 0u);

    rs_wav_line_t l = { .total = 1000u };
    uint64_t sil = 0u, take = 0u;
    rs_wav_place(&l, 300u, 100u, &sil, &take);   /* the first sound comes late: silence before it */
    WT_ASSERT(sil == 300u && take == 100u && l.written == 400u);
    rs_wav_place(&l, 480u, 100u, &sil, &take);   /* a late packet of a running sound leaves no hole */
    WT_ASSERT(sil == 0u && take == 100u);
    l.running = false;
    rs_wav_place(&l, 450u, 100u, &sil, &take);   /* started again before the file got that far */
    WT_ASSERT(sil == 0u && take == 100u && l.written == 600u);
    l.running = false;
    rs_wav_place(&l, 5000u, 100u, &sil, &take);  /* past the end */
    WT_ASSERT(sil == 400u && take == 0u && l.written == 1000u);
    rs_wav_place(&l, 5000u, 100u, &sil, &take);
    WT_ASSERT(sil == 0u && take == 0u && l.written == 1000u);
    return 0;
}

#ifndef _WIN32
#include "rs_cli_sess.h"

#include <pthread.h>
#include <time.h>
#include <unistd.h>

size_t build_link_reply(uint8_t *out, size_t cap, uint32_t error, uint32_t common, uint32_t channel);

enum { WT_CHANNELS = 4, WT_FILE = 150001 };

typedef struct {
    proven_net_listener_t listener;
    proven_tls_config_t  *tls;
    int                   refuse;     /* answer the upgrade with HTTP 403 */
    pthread_t             accept_th;
    int                   nconn;
    pthread_t             conn_th[8];
    /* what the agent saw; read after the join */
    char                  pasted[128];
    uint8_t              *file;
    size_t                file_have;
    char                  file_name[64];
    int                   over_tokens;
    int                   bad_offer;
    int                   pref_early;   /* codec preference before the first display message */
    int                   pref_seen;
    bool                  opus;       /* the sound channel sends Opus */
} wt_srv_t;

typedef struct {
    wt_srv_t           *srv;
    rs_spice_channel_t  ch;
    rs_vdagent_rx_t     rx;
    int                 tokens;
} wt_agent_t;

typedef struct { wt_srv_t *srv; proven_net_conn_t tcp; } wt_conn_t;

static proven_net_deadline_t wt_dl(void) { return proven_net_deadline_in(10000u); }

static void wt_send(wt_agent_t *a, uint16_t type, const void *p, size_t n) {
    (void)rs_spice_channel_write_msg(&a->ch, type, (proven_mem_view_t){ .ptr = p, .size = n }, wt_dl());
}

static proven_err_t wt_agent_chunk(void *ctx, proven_mem_view_t frame) {
    wt_send(ctx, RS_SPICE_MSG_MAIN_AGENT_DATA, frame.ptr, frame.size);
    return PROVEN_OK;
}

static void wt_agent_say(wt_agent_t *a, uint32_t type, const void *p, size_t n) {
    (void)rs_vdagent_chunk_message(type, 0u, (proven_mem_view_t){ .ptr = p, .size = n }, wt_agent_chunk, a);
}

static proven_err_t wt_agent_msg(void *ctx, uint32_t type, uint64_t opaque, proven_mem_view_t p) {
    (void)opaque;
    wt_agent_t *a = ctx;
    wt_srv_t *s = a->srv;
    uint8_t buf[64], sel = 0u;
    size_t n = 0u;
    uint32_t t = 0u;
    proven_mem_view_t data = { 0 };
    switch (type) {
    case RS_VD_AGENT_ANNOUNCE_CAPABILITIES: {
        uint32_t caps = (1u << RS_VD_AGENT_CAP_CLIPBOARD_BY_DEMAND) | (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION) |
                        (1u << RS_VD_AGENT_CAP_GUEST_LINEEND_CRLF);
        (void)rs_vdagent_encode_announce_caps(false, caps, buf);
        wt_agent_say(a, type, buf, 8u);
        break;
    }
    case RS_VD_AGENT_CLIPBOARD_GRAB:      /* someone pastes at once */
        (void)rs_vdagent_encode_clipboard_request(true, 0u, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT, buf, sizeof(buf), &n);
        wt_agent_say(a, RS_VD_AGENT_CLIPBOARD_REQUEST, buf, n);
        break;
    case RS_VD_AGENT_CLIPBOARD:
        if (proven_is_ok(rs_vdagent_parse_clipboard_data(true, p, &sel, &t, &data)) && data.size < sizeof(s->pasted)) {
            memcpy(s->pasted, data.ptr, data.size);
        }
        t = RS_VD_AGENT_CLIPBOARD_UTF8_TEXT;   /* then the guest copies something of its own */
        (void)rs_vdagent_encode_clipboard_grab(true, 0u, &t, 1u, buf, sizeof(buf), &n);
        wt_agent_say(a, RS_VD_AGENT_CLIPBOARD_GRAB, buf, n);
        break;
    case RS_VD_AGENT_CLIPBOARD_REQUEST: {
        static const char text[] = "게스트\r\n글자";   /* with its NUL, as some agents send it */
        proven_mem_t m = { 0 };
        proven_allocator_t al = proven_heap_allocator();
        (void)rs_vdagent_encode_clipboard_data(true, 0u, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                                               (proven_mem_view_t){ .ptr = (const uint8_t *)text, .size = sizeof(text) }, al, &m);
        wt_agent_say(a, RS_VD_AGENT_CLIPBOARD, m.ptr, m.size);
        al.free_fn(al.ctx, m.ptr);
        break;
    }
    case RS_VD_AGENT_FILE_XFER_START: {
        uint64_t size = 0u;
        (void)rs_vdagent_parse_file_xfer_start(p, &t, s->file_name, sizeof(s->file_name), &size);
        bool ok = size == WT_FILE;
        (void)rs_vdagent_encode_file_xfer_status(t, ok ? RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA
                                                       : RS_VD_AGENT_FILE_XFER_STATUS_NOT_ENOUGH_SPACE, buf);
        wt_agent_say(a, RS_VD_AGENT_FILE_XFER_STATUS, buf, 8u);
        break;
    }
    case RS_VD_AGENT_FILE_XFER_DATA:
        if (proven_is_ok(rs_vdagent_parse_file_xfer_data(p, &t, &data)) && s->file_have + data.size <= WT_FILE) {
            memcpy(s->file + s->file_have, data.ptr, data.size);
            s->file_have += data.size;
        }
        if (s->file_have == WT_FILE) {
            (void)rs_vdagent_encode_file_xfer_status(t, RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS, buf);
            wt_agent_say(a, RS_VD_AGENT_FILE_XFER_STATUS, buf, 8u);
        }
        break;
    default:
        break;
    }
    return PROVEN_OK;
}

/* Answers the HTTP upgrade by hand; the WebSocket's end as a transport. */
static bool wt_upgrade(wt_srv_t *s, proven_transport_t t, proven_transport_t *out) {
    char head[2048];
    size_t n = 0u;
    while (n + 1u < sizeof(head)) {
        if (!proven_is_ok(rs_read_exact(t, (uint8_t *)head + n, 1u, wt_dl()))) return false;
        head[++n] = '\0';
        if (n >= 4u && memcmp(head + n - 4u, "\r\n\r\n", 4u) == 0) break;
    }
    if (strstr(head, "Sec-WebSocket-Protocol: binary\r\n") == nullptr || strstr(head, "Origin: http") == nullptr ||
        strncmp(head, "GET /websockify HTTP/1.1\r\n", 26u) != 0) {
        s->bad_offer = 1;
    }
    const char *k = strstr(head, "Sec-WebSocket-Key: ");
    if (s->refuse || k == nullptr) {
        static const char no[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
        (void)rs_write_all(t, (const uint8_t *)no, sizeof(no) - 1u, wt_dl());
        return false;
    }
    k += 19;
    uint8_t acc[PROVEN_WS_ACCEPT_SIZE];
    if (!proven_is_ok(proven_ws_accept_key((proven_u8str_view_t){ .ptr = (const uint8_t *)k, .size = strcspn(k, "\r") }, acc))) return false;
    char rep[300];
    int rn = snprintf(rep, sizeof(rep), "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Protocol: binary\r\nSec-WebSocket-Accept: %.*s\r\n\r\n", (int)sizeof(acc), (const char *)acc);
    if (!proven_is_ok(rs_write_all(t, (const uint8_t *)rep, (size_t)rn, wt_dl()))) return false;
    proven_ws_conn_config_t wc = { .alloc = proven_heap_allocator(), .close_timeout_ms = 200u };
    proven_ws_conn_t *ws = nullptr;
    if (!proven_is_ok(proven_ws_conn_open(t, true, (proven_mem_view_t){ 0 }, &wc, &ws))) return false;
    if (!proven_is_ok(rs_ws_transport(proven_heap_allocator(), ws, out))) { proven_ws_conn_destroy(ws); return false; }
    return true;
}

static void *wt_conn_thread(void *arg) {
    wt_conn_t *c = arg;
    wt_srv_t *s = c->srv;
    proven_transport_t plain = proven_net_conn_transport(&c->tcp), t = plain, ws = { 0 };
    if (s->tls != nullptr && !proven_is_ok(proven_tls_transport_server(plain, s->tls, wt_dl(), &t))) goto out;
    if (!wt_upgrade(s, t, &ws)) { (void)proven_transport_close(t); goto done; }

    uint8_t lh[16], lm[256], rep[256], mech[4], cipher[128], res[4] = { 0 };
    if (!proven_is_ok(rs_read_exact(ws, lh, 16u, wt_dl())) || rs_get_u32_le(lh + 12) > sizeof(lm) ||
        !proven_is_ok(rs_read_exact(ws, lm, rs_get_u32_le(lh + 12), wt_dl()))) goto close;
    uint8_t type = lm[4];
    size_t rn = build_link_reply(rep, sizeof(rep), 0u, 0x0bu,
                                 type == RS_SPICE_CH_DISPLAY ? 1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE : 0u);
    if (!proven_is_ok(rs_write_all(ws, rep, rn, wt_dl())) || !proven_is_ok(rs_read_exact(ws, mech, 4u, wt_dl())) ||
        !proven_is_ok(rs_read_exact(ws, cipher, 128u, wt_dl())) || !proven_is_ok(rs_write_all(ws, res, 4u, wt_dl()))) goto close;

    proven_allocator_t al = proven_heap_allocator();
    wt_agent_t a = { .srv = s, .ch = { .transport = ws, .mini_header = true, .max_msg_bytes = 1u << 20 }, .tokens = 1 };
    rs_vdagent_rx_init(&a.rx, al, 1u << 20);
    if (type == RS_SPICE_CH_MAIN) {
        uint8_t mi[32] = { 0 };
        const uint32_t v[6] = { 7u, 1u, 3u, 2u, 1u, 1u };   /* session, displays, modes, client mode, agent, ONE token */
        for (size_t i = 0u; i < 6u; ++i) rs_put_u32_le(mi + i * 4u, v[i]);
        wt_send(&a, RS_SPICE_MSG_MAIN_INIT, mi, sizeof(mi));
        const uint8_t list[] = { 4, 0, 0, 0, 1, 0, 2, 0, 3, 0, 5, 0 };
        wt_send(&a, RS_SPICE_MSG_MAIN_CHANNELS_LIST, list, sizeof(list));
    } else if (type == RS_SPICE_CH_PLAYBACK && s->opus) {   /* once in Opus, one of the packets broken */
        size_t off = rs_get_u32_le(lm + 14) + (size_t)rs_get_u32_le(lm + 6) * 4u;
        if (rs_get_u32_le(lm + 10) != 1u || (rs_get_u32_le(lm + off) & (1u << RS_SPICE_PLAYBACK_CAP_OPUS)) == 0u) goto close;
        uint8_t st[14] = { 0 }, mode[6] = { 0 }, msg[4u + 250u] = { 0 };
        rs_put_u16_le(mode + 4, RS_SPICE_AUDIO_DATA_MODE_OPUS);
        rs_put_u32_le(st, 2u);
        rs_put_u16_le(st + 4, 1u);
        rs_put_u32_le(st + 6, 48000u);
        wt_send(&a, RS_SPICE_MSG_PLAYBACK_MODE, mode, sizeof(mode));
        wt_send(&a, RS_SPICE_MSG_PLAYBACK_START, st, sizeof(st));
        for (size_t i = 0u; i < 12u; ++i) {
            memcpy(msg + 4, k_opus_tone[i].data, k_opus_tone[i].size);
            wt_send(&a, RS_SPICE_MSG_PLAYBACK_DATA, msg, 4u + k_opus_tone[i].size);
        }
        memset(msg + 4, 0xff, 3u);
        wt_send(&a, RS_SPICE_MSG_PLAYBACK_DATA, msg, 7u);
    } else if (type == RS_SPICE_CH_PLAYBACK) {
        uint8_t st[14] = { 0 }, pcm[4u + 8u] = { 0, 0, 0, 0, 0x10, 0x27, 0, 0, 0, 0, 0, 0 };   /* one sample of 10000 */
        rs_put_u32_le(st, 2u);
        rs_put_u16_le(st + 4, 1u);
        rs_put_u32_le(st + 6, 44100u);
        wt_send(&a, RS_SPICE_MSG_PLAYBACK_START, st, sizeof(st));
        wt_send(&a, RS_SPICE_MSG_PLAYBACK_DATA, pcm, sizeof(pcm));
    }
    bool init = false, ready = false;
    for (;;) {
        rs_spice_msg_hdr_t h;
        proven_mem_t body = { 0 };
        if (type == RS_SPICE_CH_DISPLAY && init && !ready) {
            /* spice-server reads on while it sets the client up: a preference that comes now crashes it */
            proven_err_t e = rs_spice_channel_poll_msg(&a.ch, al, 200u, 5000u, &h, &body);
            if (e == PROVEN_ERR_AGAIN) {
                ready = true;
                wt_send(&a, RS_SPICE_MSG_DISPLAY_MARK, nullptr, 0u);
                continue;
            }
            if (!proven_is_ok(e)) break;
        } else if (!proven_is_ok(rs_spice_channel_read_msg(&a.ch, al, proven_net_deadline_in(20000u), &h, &body))) break;
        if (type == RS_SPICE_CH_DISPLAY && h.type == RS_SPICE_MSGC_DISPLAY_INIT) init = true;
        if (type == RS_SPICE_CH_DISPLAY && h.type == RS_SPICE_MSGC_DISPLAY_PREFERRED_VIDEO_CODEC_TYPE) {
            ++s->pref_seen;
            if (!ready) ++s->pref_early;
        }
        if (type == RS_SPICE_CH_MAIN && h.type == RS_SPICE_MSGC_MAIN_AGENT_DATA) {
            if (--a.tokens < 0) s->over_tokens = 1;
            (void)rs_vdagent_rx_feed(&a.rx, proven_mem_view_from_owned(body), wt_agent_msg, &a);
            uint8_t one[4] = { 1, 0, 0, 0 };
            ++a.tokens;
            wt_send(&a, RS_SPICE_MSG_MAIN_AGENT_TOKEN, one, 4u);
        }
        if (body.size > 0u) al.free_fn(al.ctx, body.ptr);
    }
    rs_vdagent_rx_destroy(&a.rx);
close:
    (void)proven_transport_close(ws);
    goto done;
out:
    (void)proven_net_close(&c->tcp);
done:
    free(c);
    return nullptr;
}

static void *wt_accept_thread(void *arg) {
    wt_srv_t *s = arg;
    while (s->nconn < 8) {
        wt_conn_t *c = calloc(1u, sizeof(*c));
        c->srv = s;
        if (!proven_is_ok(proven_net_accept(&s->listener, proven_net_deadline_in(1500u), &c->tcp, nullptr))) {
            free(c);
            break;   /* no more connections come */
        }
        if (pthread_create(&s->conn_th[s->nconn], nullptr, wt_conn_thread, c) != 0) { free(c); break; }
        ++s->nconn;
    }
    return nullptr;
}

static bool wt_start(wt_srv_t *s, uint16_t *port) {
    proven_net_addr_t bound = { 0 };
    if (!proven_is_ok(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &s->listener, &bound))) return false;
    *port = bound.port;
    return pthread_create(&s->accept_th, nullptr, wt_accept_thread, s) == 0;
}

static void wt_stop(wt_srv_t *s) {
    pthread_join(s->accept_th, nullptr);
    for (int i = 0; i < s->nconn; ++i) pthread_join(s->conn_th[i], nullptr);
    (void)proven_net_listener_close(&s->listener);
}

typedef struct { uint64_t bytes; uint32_t peak; } wt_sound_t;

static void wt_sound(void *ctx, proven_mem_view_t pcm) {
    wt_sound_t *w = ctx;
    w->bytes += pcm.size;
    uint32_t p = rs_wav_peak(pcm.ptr, pcm.size);
    if (p > w->peak) w->peak = p;
}

#define WT_PUMP_UNTIL(s, cond)                                   \
    do {                                                         \
        for (int i_ = 0; i_ < 5000 && !(cond); ++i_) {           \
            WT_ASSERT(rs_cli_pump((s), 1u));                     \
        }                                                        \
        WT_ASSERT(cond);                                         \
    } while (0)

/* Asked for Opus, the runner hands on samples; a broken packet costs only itself. */
static int wt_opus(void) {
    static rs_cli_sess_t s;
    wt_srv_t srv = { .opus = true, .file = calloc(1u, WT_FILE) };
    uint16_t port = 0u;
    char url[80];
    WT_ASSERT(srv.file != nullptr && wt_start(&srv, &port));
    snprintf(url, sizeof(url), "ws://127.0.0.1:%u/websockify", (unsigned)port);
    rs_cli_conn_opts_t o = { .ws_url = proven_u8str_view_from_cstr(url), .password = PROVEN_LIT("pw"), .timeout_ms = 5000u, .opus = true };
    WT_ASSERT(rs_cli_connect(&s, proven_heap_allocator(), &o) == 0 && s.pb_up);
    wt_sound_t snd = { 0 };
    s.sound_fn = wt_sound;
    s.sound_ctx = &snd;
    WT_PUMP_UNTIL(&s, s.pb.packets_rx == 13u);
    WT_ASSERT(s.pb.mode == RS_SPICE_AUDIO_DATA_MODE_OPUS && s.pb.frames_rx == 12u * 480u && s.pb_undecoded == 1u);
    WT_ASSERT(snd.bytes == 12u * 480u * 4u && snd.peak > 9000u && snd.peak < 11500u);
    rs_cli_close(&s);
    WT_ASSERT(s.pb_opus.st == nullptr);
    wt_stop(&srv);
    free(srv.file);
    return 0;
}

static int wt_session(proven_tls_config_t *tls, proven_mem_view_t ca) {
    static rs_cli_sess_t s;
    wt_srv_t srv = { .tls = tls, .file = calloc(1u, WT_FILE) };
    uint8_t *src = malloc(WT_FILE);
    uint16_t port = 0u;
    char url[80];
    WT_ASSERT(srv.file != nullptr && src != nullptr && wt_start(&srv, &port));
    snprintf(url, sizeof(url), "%s:%u/websockify", tls != nullptr ? "wss://localhost" : "ws://127.0.0.1", (unsigned)port);
    rs_cli_conn_opts_t o = { .ws_url = proven_u8str_view_from_cstr(url), .password = PROVEN_LIT("pw"), .ca_pem = ca, .timeout_ms = 5000u,
                             .video_mask = RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_MJPEG) };
    int rc = rs_cli_connect(&s, proven_heap_allocator(), &o);
    if (rc != 0) fprintf(stderr, "connect: %s\n", s.err);
    WT_ASSERT(rc == 0);
    WT_ASSERT(s.abs_mouse && s.agent_connected && s.pb_up);

    wt_sound_t snd = { 0 };
    s.sound_fn = wt_sound;
    s.sound_ctx = &snd;
    WT_PUMP_UNTIL(&s, rs_cli_agent_ready(&s) && s.pb.packets_rx == 1u);
    WT_ASSERT(s.pb.started && s.pb.frequency == 44100u && s.pb.channels == 2u && snd.bytes == 8u && snd.peak == 10000u);

    /* what is offered reaches the guest with its line ends; what the guest copies comes back with ours */
    WT_ASSERT(rs_cli_clip_set(&s, PROVEN_LIT("한글\nabc")));
    WT_PUMP_UNTIL(&s, s.clip_guest_new);
    WT_ASSERT(!s.clip_offered && rs_cli_clip_request(&s));
    WT_PUMP_UNTIL(&s, s.clip_in_ready);
    WT_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&s.clip_in), PROVEN_LIT("게스트\n글자")));

    /* a file larger than many tokens; keys go out in between */
    for (size_t i = 0u; i < WT_FILE; ++i) src[i] = (uint8_t)(i * 31u + (i >> 8));
    WT_ASSERT(rs_cli_upload_begin(&s, "보고서.bin", WT_FILE));
    WT_PUMP_UNTIL(&s, s.xfer_status == RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA);
    WT_ASSERT(rs_cli_upload_data(&s, (proven_mem_view_t){ .ptr = src, .size = 100000u }));
    WT_ASSERT(s.tx_bytes > 0u && rs_cli_key(&s, 0x1eu, true) && rs_cli_key(&s, 0x1eu, false));
    WT_ASSERT(rs_cli_upload_data(&s, (proven_mem_view_t){ .ptr = src + 100000u, .size = WT_FILE - 100000u }));
    WT_PUMP_UNTIL(&s, s.xfer_status == RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS);
    WT_ASSERT(s.tx_bytes == 0u);
    WT_ASSERT(rs_cli_upload_begin(&s, "big.bin", 5u));
    WT_PUMP_UNTIL(&s, s.xfer_status == RS_VD_AGENT_FILE_XFER_STATUS_NOT_ENOUGH_SPACE);

    WT_ASSERT(rs_cli_clip_set(&s, PROVEN_LIT("left in the queue")));
    rs_cli_close(&s);
    wt_stop(&srv);
    WT_ASSERT(srv.pref_early == 0 && srv.pref_seen == 1);
    WT_ASSERT(srv.nconn == WT_CHANNELS && !srv.bad_offer && !srv.over_tokens);
    WT_ASSERT(strncmp(srv.pasted, "한글\r\nabc", sizeof(srv.pasted)) == 0 || strcmp(srv.pasted, "left in the queue") == 0);
    WT_ASSERT(srv.file_have == WT_FILE && memcmp(srv.file, src, WT_FILE) == 0);
    free(srv.file);
    free(src);
    return 0;
}

/* Nothing but the asked kind of connection: each of these ends in an error, never in a session. */
static int wt_refused(proven_tls_config_t *tls, bool ask_tls, proven_mem_view_t ca, int refuse, const char *say) {
    static rs_cli_sess_t s;
    wt_srv_t srv = { .tls = tls, .refuse = refuse };
    uint16_t port = 0u;
    char url[80];
    WT_ASSERT(wt_start(&srv, &port));
    snprintf(url, sizeof(url), "%s:%u/websockify", ask_tls ? "wss://localhost" : "ws://127.0.0.1", (unsigned)port);
    rs_cli_conn_opts_t o = { .ws_url = proven_u8str_view_from_cstr(url), .password = PROVEN_LIT("pw"), .ca_pem = ca, .timeout_ms = 2000u };
    WT_ASSERT(rs_cli_connect(&s, proven_heap_allocator(), &o) == 3);
    WT_ASSERT(!s.up && s.err[0] != '\0' && (say == nullptr || strstr(s.err, say) != nullptr));
    rs_cli_close(&s);
    wt_stop(&srv);
    return 0;
}

static bool wt_slurp(const char *path, proven_u8str_t *out) {
    char buf[4096];
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return false;
    size_t n = fread(buf, 1u, sizeof(buf), f);
    fclose(f);
    proven_result_u8str_t r = proven_u8str_create_from_view(proven_heap_allocator(), (proven_u8str_view_t){ .ptr = (uint8_t *)buf, .size = n });
    *out = r.value;
    return n > 0u && proven_is_ok(r.err);
}

static int test_ws_tls(void) {
    char dir[] = "/tmp/rubraspice_ws_XXXXXX";
    WT_ASSERT(mkdtemp(dir) != nullptr);
    char cmd[2048], path[128];
    snprintf(cmd, sizeof(cmd),
             "cd %s && for c in ca other srv; do openssl ecparam -name prime256v1 -genkey -noout -out $c.key; done 2>/dev/null && "
             "openssl req -x509 -new -key ca.key -subj '/CN=WsCA' -days 1 -out ca.pem 2>/dev/null && "
             "openssl req -x509 -new -key other.key -subj '/CN=OtherCA' -days 1 -out other.pem 2>/dev/null && "
             "openssl req -new -key srv.key -subj '/CN=localhost' -out srv.csr 2>/dev/null && "
             "printf 'subjectAltName=DNS:localhost\\nextendedKeyUsage=serverAuth\\n' > ext.cnf && "
             "openssl x509 -req -in srv.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 1 -extfile ext.cnf -out srv.pem 2>/dev/null", dir);
    bool ok = system(cmd) == 0;
    proven_u8str_t t[4] = { 0 };
    static const char *const names[4] = { "ca.pem", "other.pem", "srv.pem", "srv.key" };
    for (size_t i = 0u; i < 4u; ++i) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        ok = ok && wt_slurp(path, &t[i]);
    }
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
    WT_ASSERT(ok);
    proven_tls_options_t so = {
        .alloc = proven_heap_allocator(),
        .certificate_pem = proven_mem_view_from_u8(proven_u8str_as_view(&t[2])),
        .private_key_pem = proven_mem_view_from_u8(proven_u8str_as_view(&t[3])),
        .min_version = PROVEN_TLS_VERSION_1_2,
        .max_version = PROVEN_TLS_VERSION_1_3,
    };
    proven_tls_config_t *cfg = nullptr;
    WT_ASSERT(proven_is_ok(proven_tls_config_create(&so, &cfg)));
    proven_mem_view_t ca = proven_mem_view_from_u8(proven_u8str_as_view(&t[0]));
    int bad = wt_session(cfg, ca);
    bad = bad || wt_refused(cfg, true, proven_mem_view_from_u8(proven_u8str_as_view(&t[1])), 0, nullptr);   /* another CA */
    bad = bad || wt_refused(nullptr, true, ca, 0, nullptr);                                                  /* wss, a plain server */
    proven_tls_config_destroy(cfg);
    for (size_t i = 0u; i < 4u; ++i) proven_u8str_destroy(proven_heap_allocator(), &t[i]);
    return bad;
}
#endif

/* RFC-0006 L-02: the caller's deadline holds for the dial. The listener never answers. */
static int test_ws_dial_deadline(void) {
    proven_net_listener_t ln = { 0 };
    proven_net_addr_t bound = { 0 };
    WT_ASSERT(proven_is_ok(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &ln, &bound)));
    char url[64];
    snprintf(url, sizeof(url), "ws://127.0.0.1:%u/", (unsigned)bound.port);
    rs_ws_t w = { 0 };
    WT_ASSERT(proven_is_ok(rs_ws_init(&w, proven_heap_allocator(), proven_u8str_view_from_cstr(url), (proven_mem_view_t){ 0 }, 20000u)));
    proven_transport_t t = { 0 };
    int64_t t0 = proven_time_monotonic_now();
    WT_ASSERT(rs_ws_dial(&w, t0 - 1, &t) == PROVEN_ERR_TIMEOUT);
    WT_ASSERT(!proven_is_ok(rs_ws_dial(&w, proven_net_deadline_in(200u), &t)));
    WT_ASSERT(proven_time_monotonic_now() - t0 < 5000000000);
    rs_ws_destroy(&w);
    (void)proven_net_listener_close(&ln);
    return 0;
}

int test_ws_run_all(void) {
    if (test_ws_dial_deadline() != 0) return 1;
    if (test_ws_url()) return 1;
    if (test_wav()) return 1;
#ifndef _WIN32
    if (wt_session(nullptr, (proven_mem_view_t){ 0 })) return 1;
    if (wt_opus()) return 1;
    if (wt_refused(nullptr, false, (proven_mem_view_t){ 0 }, 1, "HTTP 403")) return 1;
    if (test_ws_tls()) return 1;
#endif
    printf("rubraspice test_ws: URLs, WAV timeline, runner session over ws and wss (agent tokens, clipboard, file, sound), refusals passed\n");
    return 0;
}
