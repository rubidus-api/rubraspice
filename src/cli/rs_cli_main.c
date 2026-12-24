/* SPDX-License-Identifier: MIT */
/* rubraspice-cli: runs a script of commands against one SPICE server with no window
 * (plan script-runner, R6.1). One JSON line per command on stdout; errors also on stderr.
 * Exit: 0 all ok, 1 a command failed, 2 usage, 3 connect or authentication failed.
 * No password on the command line or in a script; no listener of any kind. */

#include "rs_cli_os.h"
#include "rs_cli_rec.h"
#include "rs_cli_sess.h"

#include "rs_core.h"
#include "rs_png.h"
#include "rs_profiles.h"
#include "rs_rec.h"
#include "rs_script.h"
#include "rs_settings.h"
#include "rs_vdagent.h"
#include "rs_video.h"
#include "rs_wav.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    RS_CLI_EXIT_OK = 0,
    RS_CLI_EXIT_FAILED = 1,
    RS_CLI_EXIT_USAGE = 2,
    RS_CLI_EXIT_CONNECT = 3,
    RS_CLI_LINE_CAP = 4096u,
    RS_CLI_PW_CAP = 512u,
    RS_CLI_AGENT_WAIT_MS = 5000u,
    RS_CLI_XFER_CHUNK = 64u * 1024u,   /* as spice-gtk sends files */
    RS_CLI_MOUSE_WAIT_MS = 5000u,
    /* Between key and button events: a guest USB keyboard or tablet is polled every few ms and
     * loses a press that goes down and up between two polls (seen on QEMU, 2026-12-19). */
    RS_CLI_INPUT_GAP_MS = 20u,   /* after connect, how long the agent may take to allow absolute positions */
};

typedef struct {
    const char *script_path;
    const char *password_env;
    const char *password_file;
    int         password_fd;       /* -1: none */
    const char *config_path;
    bool        use_stdin;
    bool        keep_going;
    bool        dry_run;
} rs_cli_args_t;

typedef struct {
    rs_cli_args_t      args;
    proven_allocator_t alloc;
    rs_cli_sess_t      sess;
    bool               connected;
    int                exit_code;
    rs_cli_dec_t      *dec;             /* JPEG and video decoders, opened at the first connect */
    bool               dec_tried;
    char               dec_why[160];
    char               fd_pw[RS_CLI_PW_CAP];   /* --password-fd can be read only once; wiped at the end */
    bool               fd_pw_read;
    rs_cli_rec_t      *rec;             /* a recording that runs beside the script */
    uint64_t           rec_t0;
    uint32_t           rec_rect[2];     /* x, y; the size is the recording's */
    uint32_t           rec_scr[2];      /* the screen it began on */
    char               rec_file[RS_SCRIPT_TEXT_CAP];
    char               rec_ended[96];   /* why it ended before record-stop */
} rs_cli_t;

/* ---- time ---- */

static uint64_t rs_cli_now_ms(void) {
    return (uint64_t)(proven_time_monotonic_now() / 1000000LL);
}

/* ---- JSON lines ---- */

typedef struct {
    proven_allocator_t alloc;
    proven_u8str_t     s;
    bool               ok;
} rs_json_t;

static void rs_json_raw(rs_json_t *j, const char *t) {
    if (j->ok) j->ok = proven_is_ok(proven_u8str_append_grow(j->alloc, &j->s, proven_u8str_view_from_cstr(t)));
}

static void rs_json_str(rs_json_t *j, const char *key, const char *val) {
    char k[64];
    snprintf(k, sizeof(k), ",\"%s\":\"", key);
    rs_json_raw(j, k);
    if (j->ok) j->ok = proven_is_ok(rs_script_json_escape(j->alloc, &j->s, proven_u8str_view_from_cstr(val)));
    rs_json_raw(j, "\"");
}

static void rs_json_num(rs_json_t *j, const char *key, uint64_t v) {
    char b[96];
    snprintf(b, sizeof(b), ",\"%s\":%llu", key, (unsigned long long)v);
    rs_json_raw(j, b);
}

static void rs_json_bool(rs_json_t *j, const char *key, bool v) {
    char b[80];
    snprintf(b, sizeof(b), ",\"%s\":%s", key, v ? "true" : "false");
    rs_json_raw(j, b);
}

static void rs_json_begin(rs_json_t *j, proven_allocator_t alloc, const rs_script_cmd_t *c) {
    *j = (rs_json_t){ .alloc = alloc, .ok = true };
    proven_result_u8str_t r = proven_u8str_create(alloc, 256u);
    if (!proven_is_ok(r.err)) { j->ok = false; return; }
    j->s = r.value;
    char b[64];
    snprintf(b, sizeof(b), "{\"line\":%u", (unsigned)c->line);
    rs_json_raw(j, b);
    rs_json_str(j, "cmd", rs_script_cmd_name(c->kind));
}

static void rs_json_end(rs_json_t *j, bool ok, uint64_t ms, const char *error) {
    rs_json_bool(j, "ok", ok);
    rs_json_num(j, "ms", ms);
    if (!ok && error != nullptr) rs_json_str(j, "error", error);
    rs_json_raw(j, "}\n");
    if (j->ok) {
        proven_u8str_view_t v = proven_u8str_as_view(&j->s);
        fwrite(v.ptr, 1u, v.size, stdout);
        fflush(stdout);
    }
    proven_u8str_destroy(j->alloc, &j->s);
}

/* ---- the password: a file, a descriptor or an environment variable the caller names, or the terminal ---- */

/* The first line, without its line ending. */
static bool rs_cli_password_line(int fd, char *pw, size_t cap, char *why, size_t why_cap) {
    size_t n = 0u;
    bool ok = true;
    for (;;) {
        char ch = 0;
        ssize_t r = read(fd, &ch, 1u);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { snprintf(why, why_cap, "cannot read the password: %s", strerror(errno)); ok = false; break; }
        if (r == 0 || ch == '\n') break;
        if (ch == '\0' || n + 1u >= cap) {
            snprintf(why, why_cap, ch == '\0' ? "the password has a NUL byte" : "the password is too long");
            ok = false;
            break;
        }
        pw[n++] = ch;
    }
    if (ok && n > 0u && pw[n - 1u] == '\r') --n;
    pw[n] = '\0';
    if (ok && n == 0u) { snprintf(why, why_cap, "the password is empty"); ok = false; }
    if (!ok) proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = cap });
    return ok;
}

static bool rs_cli_read_password(rs_cli_t *c, char *pw, size_t cap, char *why, size_t why_cap) {
    const rs_cli_args_t *a = &c->args;
    pw[0] = '\0';
    if (a->password_file != nullptr) {
        int f = rs_cli_os_open_secret(a->password_file);
        if (f < 0) {
            snprintf(why, why_cap, "cannot open the password file: %s", strerror(errno));
            return false;
        }
        bool ok = rs_cli_password_line(f, pw, cap, why, why_cap);
        close(f);
        return ok;
    }
    if (a->password_fd >= 0) {
        if (!c->fd_pw_read) {
            if (!rs_cli_password_line(a->password_fd, c->fd_pw, sizeof(c->fd_pw), why, why_cap)) return false;
            c->fd_pw_read = true;
            close(a->password_fd);
        }
        snprintf(pw, cap, "%s", c->fd_pw);
        return true;
    }
    if (a->password_env != nullptr) {
        const char *v = getenv(a->password_env);
        if (v == nullptr) {
            snprintf(why, why_cap, "the environment variable %s is not set", a->password_env);
            return false;
        }
        size_t n = strlen(v);
        if (n >= cap) { snprintf(why, why_cap, "the password is too long"); return false; }
        memcpy(pw, v, n + 1u);
        return true;
    }
    return rs_cli_os_ask_password(pw, cap, why, why_cap);
}

/* ---- files ---- */

typedef struct {
    uint8_t *ptr;
    size_t   size;
} rs_cli_buf_t;

static bool rs_cli_read_file(const char *path, size_t max, rs_cli_buf_t *out) {
    *out = (rs_cli_buf_t){ 0 };
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return false;
    bool ok = fseek(f, 0, SEEK_END) == 0;
    long sz = ok ? ftell(f) : -1;
    ok = ok && sz >= 0 && (size_t)sz <= max && fseek(f, 0, SEEK_SET) == 0;
    if (ok && sz > 0) {
        out->ptr = malloc((size_t)sz);
        ok = out->ptr != nullptr && fread(out->ptr, 1u, (size_t)sz, f) == (size_t)sz;
        out->size = ok ? (size_t)sz : 0u;
        if (!ok) { free(out->ptr); out->ptr = nullptr; }
    }
    fclose(f);
    return ok;
}

static void rs_cli_free(rs_cli_buf_t *m) {
    free(m->ptr);
    *m = (rs_cli_buf_t){ 0 };
}

/* ---- waiting ---- */

static bool rs_cli_pump_for(rs_cli_t *c, uint32_t ms) {
    uint64_t end = rs_cli_now_ms() + ms;
    do {
        if (!rs_cli_pump(&c->sess, 5u)) return false;
    } while (rs_cli_now_ms() < end);
    return true;
}

static bool rs_cli_need_session(rs_cli_t *c, char *why, size_t cap) {
    if (c->connected && c->sess.up) return true;
    if (c->connected) snprintf(why, cap, "the session went down: %s", c->sess.err);
    else snprintf(why, cap, "not connected: connect first");
    return false;
}

static bool rs_cli_need_abs_mouse(rs_cli_t *c, char *why, size_t cap) {
    uint64_t end = rs_cli_now_ms() + RS_CLI_MOUSE_WAIT_MS;
    while (!c->sess.abs_mouse && rs_cli_now_ms() < end) {
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    }
    if (c->sess.abs_mouse) return true;
    snprintf(why, cap, "mouse positions need the guest agent (SPICE client mouse mode); the server stays in server mode");
    return false;
}

static bool rs_cli_in_screen(rs_cli_t *c, int32_t x, int32_t y, char *why, size_t cap) {
    const rs_surface_t *scr = rs_cli_screen(&c->sess);
    if (scr == nullptr) { snprintf(why, cap, "no guest screen yet: wait-display first"); return false; }
    if (x < 0 || y < 0 || (uint32_t)x >= scr->width || (uint32_t)y >= scr->height) {
        snprintf(why, cap, "%d,%d is outside the guest screen (%ux%u)", (int)x, (int)y,
                 (unsigned)scr->width, (unsigned)scr->height);
        return false;
    }
    return true;
}

/* A video stream over the region that this build cannot decode: the region may be stale. */
static bool rs_cli_undecoded_stream(const rs_cli_t *c, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    const rs_display_state_t *d = &c->sess.disp;
    if (d->decode_video_fn != nullptr) return false;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        const rs_video_stream_t *v = &d->streams[i];
        if (!v->active) continue;
        if (v->dest.left < (int32_t)(x + w) && v->dest.right > (int32_t)x &&
            v->dest.top < (int32_t)(y + h) && v->dest.bottom > (int32_t)y) {
            return true;
        }
    }
    return false;
}

static bool rs_cli_region_now(rs_cli_t *c, const rs_script_cmd_t *cmd, uint32_t r[4], uint64_t *hash,
                              char *why, size_t cap) {
    const rs_surface_t *scr = rs_cli_screen(&c->sess);
    if (scr == nullptr) { snprintf(why, cap, "no guest screen yet: wait-display first"); return false; }
    if (!rs_script_region(cmd, scr->width, scr->height, &r[0], &r[1], &r[2], &r[3])) {
        snprintf(why, cap, "the region is not inside the guest screen (%ux%u)", (unsigned)scr->width, (unsigned)scr->height);
        return false;
    }
    if (hash != nullptr) *hash = rs_script_region_hash(scr->pixels, (size_t)scr->width * 4u, r[0], r[1], r[2], r[3]);
    return true;
}

/* The guest has drawn on its current screen (a new one after a mode change starts black; a
 * MARK alone does not count). */
static bool rs_cli_screen_drawn(const rs_cli_t *c) {
    const rs_display_state_t *d = &c->sess.disp;
    return rs_cli_screen(&c->sess) != nullptr && (d->primary_draws > 0u || d->primary_kept);
}

/* ---- commands ---- */

static bool rs_cli_do_connect(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (c->connected && c->sess.up) { snprintf(why, cap, "already connected: disconnect first"); return false; }
    if (c->rec != nullptr) {
        snprintf(why, cap, "the recording of the last session is still open: record-stop first");
        return false;
    }
    if (c->connected) {   /* what is left of a session that went down */
        rs_cli_close(&c->sess);
        c->connected = false;
    }
    char host[RS_SCRIPT_TEXT_CAP];
    uint16_t port = cmd->port;
    bool tls = cmd->tls != RS_TLS_OFF;
    char ca_path[RS_SCRIPT_TEXT_CAP];
    snprintf(host, sizeof(host), "%s", cmd->text);
    snprintf(ca_path, sizeof(ca_path), "%s", cmd->ca);
    if (port == 0u && !cmd->ws) {   /* a profile from the ini file */
        rs_cli_buf_t ini = { 0 };
        const char *path = c->args.config_path != nullptr ? c->args.config_path : "rubraspice.ini";
        if (!rs_cli_read_file(path, 4u * 1024u * 1024u, &ini)) {
            snprintf(why, cap, "cannot read %s (--config FILE)", path);
            return false;
        }
        rs_profile_list_t pl;
        rs_global_settings_t gs;
        rs_profile_list_init(&pl);
        rs_settings_defaults(&gs);
        proven_err_t perr = rs_config_parse(&pl, &gs, (proven_u8str_view_t){ .ptr = ini.ptr, .size = ini.size });
        rs_cli_free(&ini);
        const rs_profile_t *p = proven_is_ok(perr) ? rs_profile_list_find(&pl, proven_u8str_view_from_cstr(cmd->text)) : nullptr;
        if (p == nullptr) {
            if (proven_is_ok(perr)) snprintf(why, cap, "no profile named \"%s\" in %s", cmd->text, path);
            else snprintf(why, cap, "%s does not parse", path);
            return false;
        }
        if (p->wg_conf_sealed[0] != '\0') {
            /* Never a direct connection for a tunnelled profile. */
            snprintf(why, cap, "profile \"%s\" uses the VPN tunnel, which this runner does not have yet; not connecting directly",
                     cmd->text);
            c->exit_code = RS_CLI_EXIT_CONNECT;
            return false;
        }
        snprintf(host, sizeof(host), "%s", p->host);
        port = p->port;
        tls = p->use_tls;
        snprintf(ca_path, sizeof(ca_path), "%s", p->ca_path);
    }
    rs_cli_buf_t ca = { 0 };
    if (tls && ca_path[0] != '\0' && !rs_cli_read_file(ca_path, 1024u * 1024u, &ca)) {
        snprintf(why, cap, "cannot read the CA file %s", ca_path);
        return false;
    }
    if (!c->dec_tried) {
        c->dec_tried = true;
        c->dec = rs_cli_dec_open(c->dec_why, sizeof(c->dec_why));
    }
    char pw[RS_CLI_PW_CAP];
    if (!rs_cli_read_password(c, pw, sizeof(pw), why, cap)) {
        rs_cli_free(&ca);
        c->exit_code = RS_CLI_EXIT_CONNECT;
        return false;
    }
    rs_cli_conn_opts_t o = {
        .ws_url = cmd->ws ? proven_u8str_view_from_cstr(cmd->text) : (proven_u8str_view_t){ 0 },
        .host = proven_u8str_view_from_cstr(host),
        .port = port,
        .use_tls = tls,
        .ca_pem = (proven_mem_view_t){ .ptr = ca.ptr, .size = ca.size },
        .password = proven_u8str_view_from_cstr(pw),
        .timeout_ms = cmd->timeout_ms,
        .dec_attach = c->dec != nullptr ? rs_cli_dec_attach : nullptr,
        .dec = c->dec,
        .video_mask = rs_cli_dec_video_mask(c->dec),
    };
    int rc = rs_cli_connect(&c->sess, c->alloc, &o);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = sizeof(pw) });
    rs_cli_free(&ca);
    if (rc != 0) {
        snprintf(why, cap, "%s", c->sess.err);
        rs_cli_close(&c->sess);
        c->exit_code = RS_CLI_EXIT_CONNECT;
        return false;
    }
    c->connected = true;
    rs_json_bool(j, "tls", tls);
    if (cmd->ws) rs_json_bool(j, "websocket", true);
    rs_json_bool(j, "agent", c->sess.agent_connected);
    if (c->dec != nullptr) {
        char mt[96];
        rs_json_str(j, "decoder", rs_cli_dec_text(c->dec));
        rs_json_str(j, "streams", rs_video_mask_text(rs_cli_dec_video_mask(c->dec), mt, sizeof(mt)));
    } else {
        rs_json_str(j, "decoder", c->dec_why);   /* JPEG and video areas stay stale */
    }
    return true;
}

static bool rs_cli_do_wait_display(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    uint64_t end = rs_cli_now_ms() + cmd->timeout_ms;
    for (;;) {
        const rs_surface_t *scr = rs_cli_screen(&c->sess);
        if (scr != nullptr && rs_cli_screen_drawn(c)) {
            rs_json_num(j, "w", scr->width);
            rs_json_num(j, "h", scr->height);
            rs_json_bool(j, "agent", c->sess.agent_connected);
            rs_json_bool(j, "abs_mouse", c->sess.abs_mouse);
            return true;
        }
        if (rs_cli_now_ms() >= end) { snprintf(why, cap, "no guest screen within the timeout"); return false; }
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    }
}

/* A key event, then the gap the guest needs to see it. */
static bool rs_cli_key_ev(rs_cli_t *c, uint32_t sc, bool down) {
    return rs_cli_key(&c->sess, sc, down) && rs_cli_pump_for(c, RS_CLI_INPUT_GAP_MS);
}

static bool rs_cli_btn_ev(rs_cli_t *c, uint8_t btn, bool down) {
    return rs_cli_mouse_button(&c->sess, btn, down) && rs_cli_pump_for(c, RS_CLI_INPUT_GAP_MS);
}

static bool rs_cli_tap(rs_cli_t *c, uint32_t sc) {
    return rs_cli_key_ev(c, sc, true) && rs_cli_key_ev(c, sc, false);
}

static bool rs_cli_do_type(rs_cli_t *c, const char *text) {
    enum { SHIFT = 0x2au };
    for (size_t i = 0u; text[i] != '\0'; ++i) {
        uint32_t sc = 0u;
        bool sh = false;
        if (!rs_script_ascii_key((uint8_t)text[i], &sc, &sh)) return false;
        if (sh && !rs_cli_key_ev(c, SHIFT, true)) return false;
        if (!rs_cli_tap(c, sc)) return false;
        if (sh && !rs_cli_key_ev(c, SHIFT, false)) return false;
    }
    return true;
}

static bool rs_cli_click_at(rs_cli_t *c, uint8_t btn, int32_t x, int32_t y) {
    return rs_cli_mouse_pos(&c->sess, (uint32_t)x, (uint32_t)y) && rs_cli_pump_for(c, RS_CLI_INPUT_GAP_MS) &&
           rs_cli_btn_ev(c, btn, true) && rs_cli_btn_ev(c, btn, false);
}

static bool rs_cli_do_shot(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    uint32_t r[4];
    if (!rs_cli_region_now(c, cmd, r, nullptr, why, cap)) return false;
    const rs_surface_t *scr = rs_cli_screen(&c->sess);
    proven_u8str_t png = { 0 };
    proven_err_t err = rs_png_encode_bgrx(c->alloc, scr->pixels, scr->width, scr->height, (size_t)scr->width * 4u,
                                          r[0], r[1], r[2], r[3], &png);
    if (!proven_is_ok(err)) { snprintf(why, cap, "PNG: %s", proven_err_message(err)); return false; }
    proven_u8str_view_t v = proven_u8str_as_view(&png);
    FILE *f = fopen(cmd->text, "wb");
    bool ok = f != nullptr && fwrite(v.ptr, 1u, v.size, f) == v.size;
    if (f != nullptr && fclose(f) != 0) ok = false;
    proven_u8str_destroy(c->alloc, &png);
    if (!ok) { snprintf(why, cap, "cannot write %s: %s", cmd->text, strerror(errno)); return false; }
    rs_json_str(j, "file", cmd->text);
    rs_json_num(j, "x", r[0]);
    rs_json_num(j, "y", r[1]);
    rs_json_num(j, "w", r[2]);
    rs_json_num(j, "h", r[3]);
    if (rs_cli_undecoded_stream(c, r[0], r[1], r[2], r[3])) rs_json_str(j, "stream", "not decoded");
    if (c->sess.images_skipped > 0u) rs_json_num(j, "images_not_decoded", c->sess.images_skipped);
    const rs_display_stats_t *ds = &c->sess.disp.stats;
    if (ds->streams_created > 0u) {   /* the server sent video streams this session */
        uint8_t vc = ds->last_stream_codec < 8u ? ds->last_stream_codec : 0u;
        rs_json_str(j, "video_codec", rs_video_codec_name(vc));
        rs_json_num(j, "video_frames", ds->stream_frames);
        rs_json_num(j, "video_errors", ds->stream_errors_by_codec[vc]);
    }
    if (ds->img_jpeg > 0u) rs_json_num(j, "jpeg_images", ds->img_jpeg);
    return true;
}

static bool rs_cli_do_wait_change(rs_cli_t *c, const rs_script_cmd_t *cmd, char *why, size_t cap) {
    uint32_t r[4];
    uint64_t base = 0u, now = 0u;
    if (!rs_cli_region_now(c, cmd, r, &base, why, cap)) return false;
    uint64_t end = rs_cli_now_ms() + cmd->timeout_ms;
    for (;;) {
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
        if (!rs_cli_region_now(c, cmd, r, &now, why, cap)) return false;
        if (now != base) return true;
        if (rs_cli_now_ms() >= end) { snprintf(why, cap, "no change within the timeout"); return false; }
    }
}

static bool rs_cli_do_wait_still(rs_cli_t *c, const rs_script_cmd_t *cmd, char *why, size_t cap) {
    uint32_t r[4];
    uint64_t last = 0u, now = 0u;
    if (!rs_cli_region_now(c, cmd, r, &last, why, cap)) return false;
    uint64_t t = rs_cli_now_ms();
    uint64_t still_since = t, end = t + cmd->timeout_ms;
    for (;;) {
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
        if (!rs_cli_region_now(c, cmd, r, &now, why, cap)) return false;
        t = rs_cli_now_ms();
        if (now != last) { last = now; still_since = t; }
        if (t - still_since >= cmd->ms) return true;
        if (t >= end) { snprintf(why, cap, "the region kept changing until the timeout"); return false; }
    }
}

static bool rs_cli_do_wait_pixel(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (!rs_cli_in_screen(c, cmd->x, cmd->y, why, cap)) return false;
    uint64_t end = rs_cli_now_ms() + cmd->timeout_ms;
    const uint8_t *p = nullptr;
    for (;;) {
        const rs_surface_t *scr = rs_cli_screen(&c->sess);
        if (scr == nullptr || (uint32_t)cmd->x >= scr->width || (uint32_t)cmd->y >= scr->height) {
            snprintf(why, cap, "the guest screen changed size");
            return false;
        }
        p = scr->pixels + ((size_t)cmd->y * scr->width + (size_t)cmd->x) * 4u;
        if (rs_script_pixel_match(p, cmd->rgb, cmd->tolerance)) break;
        if (rs_cli_now_ms() >= end) {
            snprintf(why, cap, "the pixel is #%02x%02x%02x, not the colour asked, at the timeout", p[2], p[1], p[0]);
            return false;
        }
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    }
    char rgb[16];
    snprintf(rgb, sizeof(rgb), "#%02x%02x%02x", p[2], p[1], p[0]);
    rs_json_str(j, "color", rgb);
    return true;
}

static bool rs_cli_do_resolution(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (!c->sess.agent_started) { snprintf(why, cap, "the guest agent is not running: resolution needs it"); return false; }
    if (!rs_cli_resolution(&c->sess, (uint32_t)cmd->w, (uint32_t)cmd->h)) {
        snprintf(why, cap, "the request could not be sent to the guest agent");
        return false;
    }
    uint64_t end = rs_cli_now_ms() + cmd->timeout_ms;
    for (;;) {
        const rs_surface_t *scr = rs_cli_screen(&c->sess);
        if (scr != nullptr && scr->width == (uint32_t)cmd->w && scr->height == (uint32_t)cmd->h && rs_cli_screen_drawn(c)) {
            rs_json_num(j, "w", scr->width);
            rs_json_num(j, "h", scr->height);
            return true;
        }
        if (rs_cli_now_ms() >= end) {
            snprintf(why, cap, "the guest screen is %ux%u at the timeout", scr != nullptr ? (unsigned)scr->width : 0u,
                     scr != nullptr ? (unsigned)scr->height : 0u);
            return false;
        }
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    }
}

/* ---- the guest agent: clipboard and files ---- */

static bool rs_cli_need_agent(rs_cli_t *c, char *why, size_t cap) {
    uint64_t end = rs_cli_now_ms() + RS_CLI_AGENT_WAIT_MS;
    while (!rs_cli_agent_ready(&c->sess)) {
        if (rs_cli_now_ms() >= end) {
            snprintf(why, cap, "the guest agent (spice-vdagent) is not running");
            return false;
        }
        if (!rs_cli_pump(&c->sess, 10u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    }
    return true;
}

static bool rs_cli_do_clip_get(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (!rs_cli_need_agent(c, why, cap)) return false;
    rs_cli_sess_t *s = &c->sess;
    uint64_t end = rs_cli_now_ms() + cmd->timeout_ms;
    bool asked = false;
    for (;;) {
        if (s->clip_guest_new) {   /* also a newer copy while waiting for the answer to an older one */
            if (!rs_cli_clip_request(s)) { snprintf(why, cap, "the guest agent did not take the request"); return false; }
            asked = true;
        }
        if (asked && s->clip_in_ready) break;
        if (asked && s->clip_refused) { snprintf(why, cap, "the guest's clipboard gave no text"); return false; }
        if (rs_cli_now_ms() >= end) {
            snprintf(why, cap, asked ? "the guest did not send its clipboard within the timeout"
                                     : "the guest copied no text within the timeout");
            return false;
        }
        if (!rs_cli_pump(s, 10u)) { snprintf(why, cap, "the session went down: %s", s->err); return false; }
    }
    proven_u8str_view_t v = proven_u8str_as_view(&s->clip_in);
    rs_json_num(j, "bytes", v.size);
    rs_json_raw(j, ",\"text\":\"");
    if (j->ok) j->ok = proven_is_ok(rs_script_json_escape(j->alloc, &j->s, v));
    rs_json_raw(j, "\"");
    s->clip_in_ready = false;
    return true;
}

static bool rs_cli_upload_body(rs_cli_t *c, FILE *f, uint64_t size, const char *name, uint32_t timeout_ms,
                               char *why, size_t cap) {
    rs_cli_sess_t *s = &c->sess;
    if (!rs_cli_upload_begin(s, name, size)) { snprintf(why, cap, "the guest agent did not take the file"); return false; }
    uint8_t *buf = malloc(RS_CLI_XFER_CHUNK);
    if (buf == nullptr) { rs_cli_upload_cancel(s); snprintf(why, cap, "out of memory"); return false; }
    uint64_t sent = 0u, last = rs_cli_now_ms();
    size_t waiting = SIZE_MAX;
    bool all = false, ok = false;
    for (;;) {
        uint32_t st = s->xfer_status;
        if (st == RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS) {
            ok = all || size == 0u;
            if (!ok) snprintf(why, cap, "the guest ended the file early");
            break;
        }
        if (st != RS_CLI_XFER_NONE && st != RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
            snprintf(why, cap, "the guest refused the file: %s", rs_vdagent_xfer_status_name(st));
            break;
        }
        if (st == RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA && !all && s->tx_bytes < RS_CLI_XFER_CHUNK) {
            size_t want = size - sent < RS_CLI_XFER_CHUNK ? (size_t)(size - sent) : RS_CLI_XFER_CHUNK;
            if (want > 0u && fread(buf, 1u, want, f) != want) {
                snprintf(why, cap, "the file became shorter or could not be read");
                rs_cli_upload_cancel(s);
                break;
            }
            if (!rs_cli_upload_data(s, (proven_mem_view_t){ .ptr = buf, .size = want })) {
                snprintf(why, cap, "the guest agent went away");
                break;
            }
            sent += want;
            all = sent == size;
            last = rs_cli_now_ms();
        }
        if (s->tx_bytes != waiting) { waiting = s->tx_bytes; last = rs_cli_now_ms(); }   /* it moves */
        if (rs_cli_now_ms() - last >= timeout_ms) {
            snprintf(why, cap, "no progress within the timeout (%llu of %llu bytes sent)", (unsigned long long)sent,
                     (unsigned long long)size);
            rs_cli_upload_cancel(s);
            break;
        }
        if (!rs_cli_pump(s, st == RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA && s->tx_bytes == 0u && !all ? 0u : 2u)) {
            snprintf(why, cap, "the session went down: %s", s->err);
            break;
        }
    }
    free(buf);
    return ok;
}

static bool rs_cli_do_upload(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (!rs_cli_need_agent(c, why, cap)) return false;
    if (rs_vdagent_caps_has(c->sess.agent_caps, 2u, RS_VD_AGENT_CAP_FILE_XFER_DISABLED)) {
        snprintf(why, cap, "the guest agent does not accept files");
        return false;
    }
    char name[256];
    uint64_t size = 0u;
    FILE *f = fopen(cmd->text, "rb");
    if (f == nullptr || !rs_cli_os_file_size(f, &size)) {
        snprintf(why, cap, "cannot read %s: %s", cmd->text, f == nullptr ? strerror(errno) : "not a regular file");
        if (f != nullptr) fclose(f);
        return false;
    }
    bool ok = proven_is_ok(rs_vdagent_sanitize_filename(proven_u8str_view_from_cstr(cmd->text), name, sizeof(name)));
    if (!ok) snprintf(why, cap, "Windows does not allow that file name");
    ok = ok && rs_cli_upload_body(c, f, size, name, cmd->timeout_ms, why, cap);
    fclose(f);
    if (ok) {
        rs_json_str(j, "name", name);   /* where it lands is the agent's choice */
        rs_json_num(j, "bytes", size);
    }
    return ok;
}

/* ---- state and sound ---- */

static bool rs_cli_do_status(rs_cli_t *c, rs_json_t *j) {
    if (c->connected && c->sess.up) (void)rs_cli_pump(&c->sess, 0u);   /* notice a server that has gone */
    const rs_cli_sess_t *s = &c->sess;
    bool up = c->connected && s->up;
    const rs_surface_t *scr = up ? rs_cli_screen(s) : nullptr;
    uint32_t streams = 0u;
    for (size_t i = 0u; up && i < RS_DISPLAY_MAX_STREAMS; ++i) streams += s->disp.streams[i].active ? 1u : 0u;
    rs_json_bool(j, "connected", c->connected);
    rs_json_bool(j, "up", up);
    rs_json_num(j, "w", scr != nullptr ? scr->width : 0u);
    rs_json_num(j, "h", scr != nullptr ? scr->height : 0u);
    rs_json_bool(j, "agent", up && s->agent_connected);
    rs_json_bool(j, "abs_mouse", up && s->abs_mouse);
    rs_json_num(j, "streams", streams);
    rs_json_bool(j, "sound", up && s->pb_up);
    if (c->connected && !up) rs_json_str(j, "reason", s->err);
    return true;
}

static bool rs_cli_need_sound(rs_cli_t *c, char *why, size_t cap) {
    if (c->sess.pb_up) return true;
    snprintf(why, cap, "no sound: %s", c->sess.pb_why);
    return false;
}

static bool rs_cli_do_audio_stat(rs_cli_t *c, rs_json_t *j, char *why, size_t cap) {
    if (!rs_cli_pump_for(c, 50u)) { snprintf(why, cap, "the session went down: %s", c->sess.err); return false; }
    if (!rs_cli_need_sound(c, why, cap)) return false;
    const rs_audio_playback_state_t *pb = &c->sess.pb;
    rs_json_bool(j, "playing", pb->started);
    rs_json_num(j, "rate", pb->frequency);   /* 0: nothing has played yet */
    rs_json_num(j, "channels", pb->channels);
    rs_json_num(j, "packets", pb->packets_rx);
    rs_json_num(j, "frames", pb->frames_rx);
    rs_json_bool(j, "muted", pb->muted);
    if (pb->nvolume > 0u) {
        rs_json_num(j, "volume", (uint64_t)(rs_audio_volume_to_float(pb->nvolume, pb->volume) * 100.0f + 0.5f));
    }
    return true;
}

typedef struct {
    const rs_cli_sess_t *s;
    FILE         *f;
    uint64_t      t0;
    uint32_t      ms;
    uint32_t      rate, channels;   /* 0 until something plays */
    rs_wav_line_t line;
    uint64_t      heard;            /* frames that came from the guest */
    uint32_t      peak;
    bool          changed, failed;
} rs_cli_wav_t;

static void rs_cli_wav_silence(rs_cli_wav_t *r, uint64_t frames) {
    static const uint8_t zero[4096];
    uint64_t left = frames * r->channels * 2u;
    while (left > 0u && !r->failed) {
        size_t n = left < sizeof(zero) ? (size_t)left : sizeof(zero);
        r->failed = fwrite(zero, 1u, n, r->f) != n;
        left -= n;
    }
}

static void rs_cli_wav_format(rs_cli_wav_t *r, uint32_t rate, uint32_t channels) {
    r->rate = rate;
    r->channels = channels;
    r->line.total = (uint64_t)r->ms * rate / 1000u;
}

static void rs_cli_wav_sound(void *ctx, proven_mem_view_t pcm) {
    rs_cli_wav_t *r = ctx;
    const rs_audio_playback_state_t *pb = &r->s->pb;
    if (r->rate == 0u) rs_cli_wav_format(r, pb->frequency, pb->channels);
    if (pb->frequency != r->rate || pb->channels != r->channels) r->changed = true;
    if (r->changed || r->failed) return;
    size_t align = (size_t)r->channels * 2u;
    uint64_t silence = 0u, take = 0u;
    rs_wav_place(&r->line, (rs_cli_now_ms() - r->t0) * r->rate / 1000u, pcm.size / align, &silence, &take);
    rs_cli_wav_silence(r, silence);
    size_t n = (size_t)take * align;
    uint32_t p = rs_wav_peak(pcm.ptr, n);
    if (p > r->peak) r->peak = p;
    r->heard += take;
    if (n > 0u && !r->failed) r->failed = fwrite(pcm.ptr, 1u, n, r->f) != n;
}

static bool rs_cli_do_audio_wav(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (!rs_cli_need_sound(c, why, cap)) return false;
    rs_cli_sess_t *s = &c->sess;
    uint8_t hdr[RS_WAV_HEADER_SIZE] = { 0 };
    rs_cli_wav_t r = { .s = s, .ms = cmd->ms, .f = fopen(cmd->text, "wb") };
    if (r.f == nullptr || fwrite(hdr, 1u, sizeof(hdr), r.f) != sizeof(hdr)) {
        snprintf(why, cap, "cannot write %s: %s", cmd->text, strerror(errno));
        if (r.f != nullptr) fclose(r.f);
        return false;
    }
    /* What already came belongs to the time before; then the clock starts. */
    bool up = rs_cli_pump(s, 0u);
    r.t0 = rs_cli_now_ms();
    s->sound_fn = rs_cli_wav_sound;
    s->sound_ctx = &r;
    while (up && s->pb_up && !r.changed && !r.failed && rs_cli_now_ms() - r.t0 < cmd->ms) {
        up = rs_cli_pump(s, 5u);
        if (!s->pb.started) r.line.running = false;
    }
    s->sound_fn = nullptr;
    s->sound_ctx = nullptr;
    if (r.rate == 0u) rs_cli_wav_format(&r, 48000u, 2u);   /* nothing played: silence */
    if (up && s->pb_up && !r.changed) rs_cli_wav_silence(&r, r.line.total - r.line.written);
    else r.line.total = r.line.written;
    bool wrote = rs_wav_header(r.rate, r.channels, r.line.total, hdr) && !r.failed && fseek(r.f, 0, SEEK_SET) == 0 &&
                 fwrite(hdr, 1u, sizeof(hdr), r.f) == sizeof(hdr);
    if (fclose(r.f) != 0) wrote = false;
    if (!up) { snprintf(why, cap, "the session went down: %s", s->err); return false; }
    if (!s->pb_up) return rs_cli_need_sound(c, why, cap);
    if (r.changed) { snprintf(why, cap, "the guest changed its sound format; the file ends there"); return false; }
    if (!wrote) { snprintf(why, cap, "cannot write %s", cmd->text); return false; }
    rs_json_str(j, "file", cmd->text);
    rs_json_num(j, "rate", r.rate);
    rs_json_num(j, "channels", r.channels);
    rs_json_num(j, "frames", r.line.total);
    rs_json_num(j, "frames_played", r.heard);   /* the rest is silence */
    rs_json_num(j, "peak", r.peak);
    return true;
}

/* ---- recording: runs beside the other commands until record-stop, disconnect or the end ---- */

static void rs_cli_rec_tick(void *ctx) {
    rs_cli_t *c = ctx;
    if (c->rec_ended[0] != '\0') return;
    uint64_t ms = rs_cli_now_ms() - c->rec_t0;
    const rs_surface_t *scr = rs_cli_screen(&c->sess);
    if (scr != nullptr && (scr->width != c->rec_scr[0] || scr->height != c->rec_scr[1])) {
        snprintf(c->rec_ended, sizeof(c->rec_ended), "the guest changed its screen size; the recording ends there");
        rs_cli_rec_finish(c->rec);
        return;
    }
    if (!c->sess.pb.started) rs_cli_rec_sound_stopped(c->rec);
    rs_cli_rec_picture(c->rec, ms, scr != nullptr ? scr->pixels : nullptr, scr != nullptr ? (size_t)scr->width * 4u : 0u,
                       c->rec_rect[0], c->rec_rect[1]);
}

static void rs_cli_rec_hear(void *ctx, proven_mem_view_t pcm) {
    rs_cli_t *c = ctx;
    if (c->rec_ended[0] != '\0') return;
    rs_cli_rec_sound(c->rec, rs_cli_now_ms() - c->rec_t0, pcm.ptr, pcm.size, c->sess.pb.channels, c->sess.pb.frequency);
}

static bool rs_cli_do_record_start(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    if (c->rec != nullptr) { snprintf(why, cap, "already recording %s: record-stop first", c->rec_file); return false; }
    uint32_t r[4];
    if (!rs_cli_region_now(c, cmd, r, nullptr, why, cap)) return false;
    r[2] &= ~1u;   /* 4:2:0 pictures have even sides */
    r[3] &= ~1u;
    FILE *f = fopen(cmd->text, "wb");   /* a bad path is told now, not at the end */
    if (f == nullptr || fclose(f) != 0) { snprintf(why, cap, "cannot write %s: %s", cmd->text, strerror(errno)); return false; }
    rs_cli_sess_t *s = &c->sess;
    uint32_t rate = !s->pb_up ? 0u : s->pb.frequency == 44100u ? 44100u : 48000u;
    rs_cli_enc_opts_t o = { .path = cmd->text, .w = r[2], .h = r[3], .fps = cmd->fps, .rate = rate, .hide_env = c->args.password_env };
    snprintf(c->rec_file, sizeof(c->rec_file), "%s", cmd->text);
    o.path = c->rec_file;   /* outlives the command */
    c->rec = rs_cli_rec_start(&o, why, cap);
    if (c->rec == nullptr) { (void)remove(cmd->text); return false; }
    /* What waited while the encoder started belongs to the time before; then the clock starts. */
    bool up = true;
    for (uint64_t end = rs_cli_now_ms() + 100u; up && rs_cli_now_ms() < end;) up = rs_cli_pump(s, 2u);
    const rs_surface_t *scr = rs_cli_screen(s);
    c->rec_rect[0] = r[0];
    c->rec_rect[1] = r[1];
    c->rec_scr[0] = scr != nullptr ? scr->width : 0u;
    c->rec_scr[1] = scr != nullptr ? scr->height : 0u;
    c->rec_ended[0] = '\0';
    if (!up || scr == nullptr || r[0] + r[2] > scr->width || r[1] + r[3] > scr->height) {
        char ignore[256];
        (void)rs_cli_rec_free(c->rec, true, ignore, sizeof(ignore));
        c->rec = nullptr;
        (void)remove(cmd->text);
        if (up) snprintf(why, cap, "the guest screen changed size");
        else snprintf(why, cap, "the session went down: %s", s->err);
        return false;
    }
    c->rec_t0 = rs_cli_now_ms();
    s->rec_ctx = c;
    s->rec_sound_fn = rs_cli_rec_hear;
    s->rec_tick_fn = rs_cli_rec_tick;
    rs_cli_rec_tick(c);   /* the first picture is the screen now */
    rs_cli_rec_info_t in;
    rs_cli_rec_info(c->rec, &in);
    rs_json_str(j, "file", cmd->text);
    rs_json_num(j, "x", r[0]);
    rs_json_num(j, "y", r[1]);
    rs_json_num(j, "w", in.w);
    rs_json_num(j, "h", in.h);
    rs_json_num(j, "fps", in.fps);
    rs_json_str(j, "codec", in.codec);
    rs_json_bool(j, "sound", in.rate != 0u);
    return true;
}

/* Ends the recording and waits until the file is whole, keeping the session alive meanwhile. `j` may
 * be nullptr. False: the file is not good, or it ended early. */
static bool rs_cli_rec_end(rs_cli_t *c, uint32_t timeout_ms, rs_json_t *j, char *why, size_t cap) {
    rs_cli_sess_t *s = &c->sess;
    if (c->rec_ended[0] == '\0' && c->connected && s->up) rs_cli_rec_tick(c);
    s->rec_tick_fn = nullptr;
    s->rec_sound_fn = nullptr;
    rs_cli_rec_finish(c->rec);
    uint64_t end = rs_cli_now_ms() + timeout_ms;
    while (!rs_cli_rec_done(c->rec) && rs_cli_now_ms() < end) {
        if (c->connected && s->up) (void)rs_cli_pump(s, 5u);
        else proven_time_sleep(5u);
    }
    rs_cli_rec_info_t in;
    rs_cli_rec_info(c->rec, &in);
    bool ok = rs_cli_rec_free(c->rec, !rs_cli_rec_done(c->rec), why, cap);
    c->rec = nullptr;
    if (j != nullptr) {
        rs_json_str(j, "file", c->rec_file);
        rs_json_num(j, "frames", ok ? in.frames : 0u);
        rs_json_num(j, "duration_ms", ok ? in.frames * 1000u / in.fps : 0u);
        rs_json_num(j, "late", in.late);
    }
    if (ok && c->rec_ended[0] != '\0') { snprintf(why, cap, "%s", c->rec_ended); return false; }
    return ok;
}

static bool rs_cli_exec(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    switch (cmd->kind) {
    case RS_CMD_CONNECT:
        return rs_cli_do_connect(c, cmd, j, why, cap);
    case RS_CMD_PRINT:
        rs_json_str(j, "text", cmd->text);
        return true;
    case RS_CMD_STATUS:
        return rs_cli_do_status(c, j);
    case RS_CMD_RECORD_STOP:   /* also after the session went down: the file ends there */
        if (c->rec == nullptr) { snprintf(why, cap, "no recording runs: record-start first"); return false; }
        return rs_cli_rec_end(c, cmd->timeout_ms, j, why, cap);
    case RS_CMD_DISCONNECT: {
        if (!c->connected) break;   /* "not connected" below */
        bool good = c->rec == nullptr || rs_cli_rec_end(c, RS_SCRIPT_RECORD_STOP_MS, j, why, cap);
        rs_cli_close(&c->sess);     /* also one that went down */
        c->connected = false;
        return good;
    }
    default:
        break;
    }
    if (!rs_cli_need_session(c, why, cap)) return false;
    bool ok = true;
    switch (cmd->kind) {
    case RS_CMD_WAIT_DISPLAY:
        return rs_cli_do_wait_display(c, cmd, j, why, cap);
    case RS_CMD_SLEEP:
        ok = rs_cli_pump_for(c, cmd->ms);
        break;
    case RS_CMD_KEY:
        for (uint32_t i = 0u; ok && i < cmd->nkeys; ++i) ok = rs_cli_key_ev(c, cmd->keys[i], true);
        for (uint32_t i = cmd->nkeys; ok && i > 0u; --i) ok = rs_cli_key_ev(c, cmd->keys[i - 1u], false);
        break;
    case RS_CMD_KEY_DOWN:
    case RS_CMD_KEY_UP:
        ok = rs_cli_key_ev(c, cmd->keys[0], cmd->kind == RS_CMD_KEY_DOWN);
        break;
    case RS_CMD_TYPE:
        ok = rs_cli_do_type(c, cmd->text);
        break;
    case RS_CMD_MOUSE_MOVE:
    case RS_CMD_CLICK:
    case RS_CMD_DOUBLE_CLICK:
    case RS_CMD_DRAG:
    case RS_CMD_WHEEL: {
        bool has_pos = cmd->kind != RS_CMD_WHEEL || cmd->has_pos;
        if (has_pos && (!rs_cli_need_abs_mouse(c, why, cap) || !rs_cli_in_screen(c, cmd->x, cmd->y, why, cap))) return false;
        if (cmd->kind == RS_CMD_DRAG && !rs_cli_in_screen(c, cmd->x2, cmd->y2, why, cap)) return false;
        uint8_t btn = (uint8_t)cmd->button;
        if (cmd->kind == RS_CMD_MOUSE_MOVE) {
            ok = rs_cli_mouse_pos(&c->sess, (uint32_t)cmd->x, (uint32_t)cmd->y) && rs_cli_pump_for(c, 10u);
        } else if (cmd->kind == RS_CMD_CLICK) {
            ok = rs_cli_click_at(c, btn, cmd->x, cmd->y);
        } else if (cmd->kind == RS_CMD_DOUBLE_CLICK) {
            ok = rs_cli_click_at(c, btn, cmd->x, cmd->y) && rs_cli_pump_for(c, 60u) && rs_cli_click_at(c, btn, cmd->x, cmd->y);
        } else if (cmd->kind == RS_CMD_DRAG) {
            ok = rs_cli_mouse_pos(&c->sess, (uint32_t)cmd->x, (uint32_t)cmd->y) && rs_cli_pump_for(c, RS_CLI_INPUT_GAP_MS) &&
                 rs_cli_btn_ev(c, btn, true);
            for (int step = 1; ok && step <= 10; ++step) {
                int32_t px = cmd->x + (cmd->x2 - cmd->x) * step / 10;
                int32_t py = cmd->y + (cmd->y2 - cmd->y) * step / 10;
                ok = rs_cli_mouse_pos(&c->sess, (uint32_t)px, (uint32_t)py) && rs_cli_pump_for(c, 15u);
            }
            ok = ok && rs_cli_btn_ev(c, btn, false);
        } else {
            if (has_pos) ok = rs_cli_mouse_pos(&c->sess, (uint32_t)cmd->x, (uint32_t)cmd->y) && rs_cli_pump_for(c, 10u);
            uint8_t wb = cmd->wheel < 0 ? RS_SPICE_MOUSE_BUTTON_UP : RS_SPICE_MOUSE_BUTTON_DOWN;
            int32_t n = cmd->wheel < 0 ? -cmd->wheel : cmd->wheel;
            for (int32_t i = 0; ok && i < n; ++i) {
                ok = rs_cli_btn_ev(c, wb, true) && rs_cli_btn_ev(c, wb, false);
            }
        }
        ok = ok && rs_cli_pump(&c->sess, 0u);
        break;
    }
    case RS_CMD_CLIP_SET:
        if (!rs_cli_need_agent(c, why, cap)) return false;
        if (!rs_cli_clip_set(&c->sess, proven_u8str_view_from_cstr(cmd->text))) {
            snprintf(why, cap, "the guest agent did not take the clipboard");
            return false;
        }
        ok = rs_cli_pump_for(c, RS_CLI_INPUT_GAP_MS);
        break;
    case RS_CMD_CLIP_GET:
        return rs_cli_do_clip_get(c, cmd, j, why, cap);
    case RS_CMD_UPLOAD:
        return rs_cli_do_upload(c, cmd, j, why, cap);
    case RS_CMD_AUDIO_STAT:
        return rs_cli_do_audio_stat(c, j, why, cap);
    case RS_CMD_AUDIO_WAV:
        return rs_cli_do_audio_wav(c, cmd, j, why, cap);
    case RS_CMD_RECORD_START:
        return rs_cli_do_record_start(c, cmd, j, why, cap);
    case RS_CMD_SHOT:
        return rs_cli_do_shot(c, cmd, j, why, cap);
    case RS_CMD_WAIT_CHANGE:
        return rs_cli_do_wait_change(c, cmd, why, cap);
    case RS_CMD_WAIT_STILL:
        return rs_cli_do_wait_still(c, cmd, why, cap);
    case RS_CMD_WAIT_PIXEL:
        return rs_cli_do_wait_pixel(c, cmd, j, why, cap);
    case RS_CMD_RESOLUTION:
        return rs_cli_do_resolution(c, cmd, j, why, cap);
    default:
        snprintf(why, cap, "not supported");
        return false;
    }
    if (!ok) snprintf(why, cap, "the session went down: %s", c->sess.err);
    return ok;
}

/* Runs one line; false when it failed (a parse error or a command that did not succeed). */
static bool rs_cli_run_line(rs_cli_t *c, proven_u8str_view_t line, uint32_t lineno) {
    rs_script_cmd_t *cmd = malloc(sizeof(*cmd));
    if (cmd == nullptr) return false;
    char perr[RS_SCRIPT_ERR_CAP];
    bool ok = false;
    proven_err_t err = rs_script_parse_line(line, lineno, cmd, perr, sizeof(perr));
    if (!proven_is_ok(err)) {
        char b[RS_SCRIPT_ERR_CAP + 64];
        rs_json_t j = { .alloc = c->alloc, .ok = true };
        proven_result_u8str_t r = proven_u8str_create(c->alloc, 128u);
        if (proven_is_ok(r.err)) {
            j.s = r.value;
            snprintf(b, sizeof(b), "{\"line\":%u,\"cmd\":\"parse\"", (unsigned)lineno);
            rs_json_raw(&j, b);
            rs_json_end(&j, false, 0u, perr);
        }
        fprintf(stderr, "rubraspice-cli: %s\n", perr);
    } else if (cmd->kind == RS_CMD_NONE) {
        ok = true;   /* blank or comment: no output */
    } else {
        rs_json_t j;
        rs_json_begin(&j, c->alloc, cmd);
        char why[3 * RS_SCRIPT_TEXT_CAP] = "";
        uint64_t t0 = rs_cli_now_ms();
        ok = c->args.dry_run ? true : rs_cli_exec(c, cmd, &j, why, sizeof(why));
        rs_json_end(&j, ok, rs_cli_now_ms() - t0, why);
        if (!ok) fprintf(stderr, "rubraspice-cli: line %u: %s: %s\n", (unsigned)lineno, rs_script_cmd_name(cmd->kind), why);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)cmd, .size = sizeof(*cmd) });
    free(cmd);
    return ok;
}

static void rs_cli_strip_eol(proven_u8str_view_t *v) {
    while (v->size > 0u && (v->ptr[v->size - 1u] == '\n' || v->ptr[v->size - 1u] == '\r')) --v->size;
}

/* A file: every line in order; stops at the first failure unless --keep-going. */
static void rs_cli_run_file(rs_cli_t *c) {
    rs_cli_buf_t text = { 0 };
    if (!rs_cli_read_file(c->args.script_path, 16u * 1024u * 1024u, &text) && text.size == 0u) {
        FILE *probe = fopen(c->args.script_path, "rb");
        if (probe == nullptr) {
            fprintf(stderr, "rubraspice-cli: cannot read %s\n", c->args.script_path);
            c->exit_code = RS_CLI_EXIT_USAGE;
            return;
        }
        fclose(probe);   /* an empty file */
    }
    size_t start = 0u;
    uint32_t lineno = 0u;
    while (start < text.size) {
        size_t end = start;
        while (end < text.size && text.ptr[end] != '\n') ++end;
        proven_u8str_view_t line = { .ptr = text.ptr + start, .size = end - start };
        rs_cli_strip_eol(&line);
        ++lineno;
        if (!rs_cli_run_line(c, line, lineno)) {
            if (c->exit_code == RS_CLI_EXIT_OK) c->exit_code = RS_CLI_EXIT_FAILED;
            if (!c->args.keep_going || c->exit_code == RS_CLI_EXIT_CONNECT) break;
        }
        start = end + 1u;
    }
    rs_cli_free(&text);
}

/* Standard input: one command at a time, each answered before the next is read; the session is
 * kept alive while it waits. A failed command does not end the run (the caller decides). */
static void rs_cli_run_stdin(rs_cli_t *c) {
    char buf[RS_CLI_LINE_CAP];
    size_t have = 0u;
    uint32_t lineno = 0u;
    bool eof = false;
    bool any_failed = false;
    while (!eof || have > 0u) {
        char *nl = memchr(buf, '\n', have);
        if (nl == nullptr && !eof) {
            if (have == sizeof(buf)) {
                fprintf(stderr, "rubraspice-cli: a line longer than %u bytes\n", (unsigned)sizeof(buf));
                c->exit_code = RS_CLI_EXIT_USAGE;
                return;
            }
            int r = rs_cli_os_stdin(buf + have, sizeof(buf) - have, (c->connected && c->sess.up) ? 5u : 200u);
            if (r > 0) have += (size_t)r;
            else if (r < 0) eof = true;
            if (c->connected && c->sess.up) (void)rs_cli_pump(&c->sess, 0u);
            continue;
        }
        size_t len = nl != nullptr ? (size_t)(nl - buf) : have;
        proven_u8str_view_t line = { .ptr = (const uint8_t *)buf, .size = len };
        rs_cli_strip_eol(&line);
        ++lineno;
        if (!rs_cli_run_line(c, line, lineno)) any_failed = true;
        size_t used = nl != nullptr ? len + 1u : len;
        memmove(buf, buf + used, have - used);
        have -= used;
    }
    if (any_failed && c->exit_code == RS_CLI_EXIT_OK) c->exit_code = RS_CLI_EXIT_FAILED;
}

static void rs_cli_usage(FILE *f) {
    fprintf(f,
        "usage: rubraspice-cli [options] <script>\n"
        "       rubraspice-cli [options] --stdin\n"
        "\n"
        "Runs SPICE commands (connect, key, type, click, shot, record-start, wait-...) with no window and prints\n"
        "one JSON line per command. The password is never an argument or a script line.\n"
        "\n"
        "  --stdin              read commands one at a time from standard input\n"
        "  --password-file FILE take the SPICE password from the first line of FILE\n"
        "  --password-fd N      ... from the first line of open file descriptor N\n"
        "  --password-env NAME  ... from environment variable NAME\n"
        "                       (otherwise it is asked on the terminal)\n"
        "  --config FILE        rubraspice.ini with the profiles for `connect <profile>`\n"
        "                       (default: ./rubraspice.ini)\n"
        "  --keep-going         a script goes on after a failed command\n"
        "  --dry-run            only check the script\n"
        "  --version, --help\n"
        "\n"
        "exit: 0 all ok, 1 a command failed, 2 usage, 3 connect or authentication failed\n");
}

int main(int argc, char **argv) {
    rs_cli_t *c = calloc(1u, sizeof(*c));
    if (c == nullptr) return RS_CLI_EXIT_USAGE;
    c->alloc = proven_heap_allocator();
    c->args.password_fd = -1;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "--stdin") == 0) c->args.use_stdin = true;
        else if (strcmp(a, "--keep-going") == 0) c->args.keep_going = true;
        else if (strcmp(a, "--dry-run") == 0) c->args.dry_run = true;
        else if (strcmp(a, "--password-env") == 0 && i + 1 < argc) c->args.password_env = argv[++i];
        else if (strcmp(a, "--password-file") == 0 && i + 1 < argc) c->args.password_file = argv[++i];
        else if (strcmp(a, "--password-fd") == 0 && i + 1 < argc) {
            char *end = nullptr;
            long fd = strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || fd < 0 || fd > 1048576 || !rs_cli_os_fd_ok((int)fd)) {
                fprintf(stderr, "rubraspice-cli: --password-fd needs the number of an open descriptor\n");
                free(c);
                return RS_CLI_EXIT_USAGE;
            }
            c->args.password_fd = (int)fd;
        }
        else if (strcmp(a, "--config") == 0 && i + 1 < argc) c->args.config_path = argv[++i];
        else if (strcmp(a, "--version") == 0) { proven_u8str_view_t ver = rs_version_string(); printf("rubraspice-cli %.*s\n", (int)ver.size, (const char *)ver.ptr); free(c); return 0; }
        else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { rs_cli_usage(stdout); free(c); return 0; }
        else if (strncmp(a, "--pass", 6) == 0 || strncmp(a, "--ticket", 8) == 0) {
            fprintf(stderr, "rubraspice-cli: a password is never taken as an argument; use --password-file FILE,\n"
                            "--password-fd N or --password-env NAME\n");
            free(c);
            return RS_CLI_EXIT_USAGE;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "rubraspice-cli: unknown option %s\n", a);
            rs_cli_usage(stderr);
            free(c);
            return RS_CLI_EXIT_USAGE;
        } else if (c->args.script_path == nullptr) c->args.script_path = a;
        else { rs_cli_usage(stderr); free(c); return RS_CLI_EXIT_USAGE; }
    }
    int sources = (c->args.password_env != nullptr) + (c->args.password_file != nullptr) + (c->args.password_fd >= 0);
    if (sources > 1 || (c->args.use_stdin && c->args.password_fd == STDIN_FILENO)) {
        fprintf(stderr, "rubraspice-cli: give one password source, and not standard input together with --stdin\n");
        free(c);
        return RS_CLI_EXIT_USAGE;
    }
    if (c->args.use_stdin == (c->args.script_path != nullptr)) {
        rs_cli_usage(stderr);
        free(c);
        return RS_CLI_EXIT_USAGE;
    }
    rs_cli_os_begin();
    if (c->args.use_stdin) rs_cli_run_stdin(c);
    else rs_cli_run_file(c);
    if (c->rec != nullptr) {   /* the script ended without record-stop */
        char why[512] = "";
        if (!rs_cli_rec_end(c, RS_SCRIPT_RECORD_STOP_MS, nullptr, why, sizeof(why))) {
            fprintf(stderr, "rubraspice-cli: recording %s: %s\n", c->rec_file, why);
            if (c->exit_code == RS_CLI_EXIT_OK) c->exit_code = RS_CLI_EXIT_FAILED;
        }
    }
    if (c->connected) rs_cli_close(&c->sess);
    rs_cli_dec_close(c->dec);
    rs_cli_os_end();
    int rc = c->exit_code;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)c->fd_pw, .size = sizeof(c->fd_pw) });
    free(c);
    return rc;
}
