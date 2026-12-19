/* SPDX-License-Identifier: MIT */
/* rubraspice-cli: runs a script of commands against one SPICE server with no window
 * (plan script-runner, R6.1). One JSON line per command on stdout; errors also on stderr.
 * Exit: 0 all ok, 1 a command failed, 2 usage, 3 connect or authentication failed.
 * No password on the command line or in a script; no listener of any kind. */

#include "rs_cli_sess.h"

#include "rs_core.h"
#include "rs_png.h"
#include "rs_profiles.h"
#include "rs_script.h"
#include "rs_settings.h"
#include "rs_video.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

enum {
    RS_CLI_EXIT_OK = 0,
    RS_CLI_EXIT_FAILED = 1,
    RS_CLI_EXIT_USAGE = 2,
    RS_CLI_EXIT_CONNECT = 3,
    RS_CLI_LINE_CAP = 4096u,
    RS_CLI_PW_CAP = 512u,
    RS_CLI_MOUSE_WAIT_MS = 5000u,
    /* Between key and button events: a guest USB keyboard or tablet is polled every few ms and
     * loses a press that goes down and up between two polls (seen on QEMU, 2026-12-19). */
    RS_CLI_INPUT_GAP_MS = 20u,   /* after connect, how long the agent may take to allow absolute positions */
};

typedef struct {
    const char *script_path;
    const char *password_env;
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
    rs_ffmpeg_t       *ffmpeg;          /* opened at the first connect */
    bool               ffmpeg_tried;
    char               ffmpeg_why[160];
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

/* ---- the password: an environment variable the caller names, or the terminal ---- */

static bool rs_cli_read_password(const rs_cli_args_t *a, char *pw, size_t cap, char *why, size_t why_cap) {
    pw[0] = '\0';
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
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(why, why_cap, "no terminal to ask for the password: use --password-env NAME");
        return false;
    }
    struct termios old, quiet;
    bool restore = tcgetattr(fd, &old) == 0;
    if (restore) {
        quiet = old;
        quiet.c_lflag &= (tcflag_t)~(ECHO | ECHONL);
        (void)tcsetattr(fd, TCSAFLUSH, &quiet);
    }
    static const char prompt[] = "SPICE password: ";
    (void)!write(fd, prompt, sizeof(prompt) - 1u);
    size_t n = 0u;
    bool ok = true;
    for (;;) {
        char ch = 0;
        ssize_t r = read(fd, &ch, 1u);
        if (r <= 0 || ch == '\n' || ch == '\r') { ok = r > 0 || n > 0u; break; }
        if (n + 1u >= cap) { ok = false; break; }
        pw[n++] = ch;
    }
    pw[n] = '\0';
    (void)!write(fd, "\n", 1u);
    if (restore) (void)tcsetattr(fd, TCSAFLUSH, &old);
    close(fd);
    if (!ok) snprintf(why, why_cap, "no password was read");
    return ok;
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
    if (c->connected) { snprintf(why, cap, "already connected: disconnect first"); return false; }
    char host[RS_SCRIPT_TEXT_CAP];
    uint16_t port = cmd->port;
    bool tls = cmd->tls != RS_TLS_OFF;
    char ca_path[RS_SCRIPT_TEXT_CAP];
    snprintf(host, sizeof(host), "%s", cmd->text);
    snprintf(ca_path, sizeof(ca_path), "%s", cmd->ca);
    if (port == 0u) {   /* a profile from the ini file */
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
    if (!c->ffmpeg_tried) {
        c->ffmpeg_tried = true;
        c->ffmpeg = rs_ffmpeg_open(c->ffmpeg_why, sizeof(c->ffmpeg_why));
    }
    char pw[RS_CLI_PW_CAP];
    if (!rs_cli_read_password(&c->args, pw, sizeof(pw), why, cap)) {
        rs_cli_free(&ca);
        c->exit_code = RS_CLI_EXIT_CONNECT;
        return false;
    }
    rs_cli_conn_opts_t o = {
        .host = proven_u8str_view_from_cstr(host),
        .port = port,
        .use_tls = tls,
        .ca_pem = (proven_mem_view_t){ .ptr = ca.ptr, .size = ca.size },
        .password = proven_u8str_view_from_cstr(pw),
        .timeout_ms = cmd->timeout_ms,
        .ffmpeg = c->ffmpeg,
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
    rs_json_bool(j, "agent", c->sess.agent_connected);
    if (c->ffmpeg != nullptr) {
        char mt[96];
        rs_json_str(j, "decoder", rs_ffmpeg_version_text(c->ffmpeg));
        rs_json_str(j, "streams", rs_video_mask_text(rs_ffmpeg_video_mask(c->ffmpeg), mt, sizeof(mt)));
    } else {
        rs_json_str(j, "decoder", c->ffmpeg_why);   /* JPEG and video areas stay stale */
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

static bool rs_cli_exec(rs_cli_t *c, const rs_script_cmd_t *cmd, rs_json_t *j, char *why, size_t cap) {
    switch (cmd->kind) {
    case RS_CMD_CONNECT:
        return rs_cli_do_connect(c, cmd, j, why, cap);
    case RS_CMD_PRINT:
        rs_json_str(j, "text", cmd->text);
        return true;
    default:
        break;
    }
    if (!rs_cli_need_session(c, why, cap)) return false;
    bool ok = true;
    switch (cmd->kind) {
    case RS_CMD_DISCONNECT:
        rs_cli_close(&c->sess);
        c->connected = false;
        return true;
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
            struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
            int pr = poll(&pfd, 1, (c->connected && c->sess.up) ? 5 : 200);
            if (pr > 0) {
                ssize_t r = read(STDIN_FILENO, buf + have, sizeof(buf) - have);
                if (r > 0) have += (size_t)r;
                else if (r == 0 || errno != EINTR) eof = true;
            }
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
        "Runs SPICE commands (connect, key, type, click, shot, wait-...) with no window and prints\n"
        "one JSON line per command. The password is never an argument or a script line.\n"
        "\n"
        "  --stdin              read commands one at a time from standard input\n"
        "  --password-env NAME  take the SPICE password from environment variable NAME\n"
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
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "--stdin") == 0) c->args.use_stdin = true;
        else if (strcmp(a, "--keep-going") == 0) c->args.keep_going = true;
        else if (strcmp(a, "--dry-run") == 0) c->args.dry_run = true;
        else if (strcmp(a, "--password-env") == 0 && i + 1 < argc) c->args.password_env = argv[++i];
        else if (strcmp(a, "--config") == 0 && i + 1 < argc) c->args.config_path = argv[++i];
        else if (strcmp(a, "--version") == 0) { proven_u8str_view_t ver = rs_version_string(); printf("rubraspice-cli %.*s\n", (int)ver.size, (const char *)ver.ptr); free(c); return 0; }
        else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { rs_cli_usage(stdout); free(c); return 0; }
        else if (strncmp(a, "--pass", 6) == 0 || strncmp(a, "--ticket", 8) == 0) {
            fprintf(stderr, "rubraspice-cli: a password is never taken as an argument; use --password-env NAME\n");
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
    if (c->args.use_stdin == (c->args.script_path != nullptr)) {
        rs_cli_usage(stderr);
        free(c);
        return RS_CLI_EXIT_USAGE;
    }
    if (c->args.use_stdin) rs_cli_run_stdin(c);
    else rs_cli_run_file(c);
    if (c->connected) rs_cli_close(&c->sess);
    rs_ffmpeg_close(c->ffmpeg);
    int rc = c->exit_code;
    free(c);
    return rc;
}
