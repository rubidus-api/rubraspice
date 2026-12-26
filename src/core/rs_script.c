/* SPDX-License-Identifier: MIT */
#include "rs_script.h"

#include "rs_rec.h"
#include "rs_ws.h"

#include <stdio.h>
#include <string.h>

/* ---- keys ---- */

#define RS_EXT(sc) ((uint32_t)(((uint32_t)(sc) << 8) | 0xe0u))

typedef struct {
    const char *name;
    uint32_t    code;
} rs_key_name_t;

static const rs_key_name_t k_rs_keys[] = {
    { "esc", 0x01u }, { "escape", 0x01u }, { "minus", 0x0cu }, { "equal", 0x0du }, { "equals", 0x0du },
    { "backspace", 0x0eu }, { "bksp", 0x0eu }, { "tab", 0x0fu }, { "lbracket", 0x1au }, { "rbracket", 0x1bu },
    { "enter", 0x1cu }, { "return", 0x1cu }, { "ctrl", 0x1du }, { "lctrl", 0x1du }, { "control", 0x1du },
    { "semicolon", 0x27u }, { "quote", 0x28u }, { "apostrophe", 0x28u }, { "grave", 0x29u }, { "backtick", 0x29u },
    { "shift", 0x2au }, { "lshift", 0x2au }, { "backslash", 0x2bu }, { "comma", 0x33u }, { "period", 0x34u },
    { "dot", 0x34u }, { "slash", 0x35u }, { "rshift", 0x36u }, { "kpmultiply", 0x37u }, { "kpstar", 0x37u },
    { "alt", 0x38u }, { "lalt", 0x38u }, { "space", 0x39u }, { "capslock", 0x3au }, { "numlock", 0x45u },
    { "scrolllock", 0x46u }, { "kp7", 0x47u }, { "kp8", 0x48u }, { "kp9", 0x49u }, { "kpminus", 0x4au },
    { "kp4", 0x4bu }, { "kp5", 0x4cu }, { "kp6", 0x4du }, { "kpplus", 0x4eu }, { "kp1", 0x4fu }, { "kp2", 0x50u },
    { "kp3", 0x51u }, { "kp0", 0x52u }, { "kpdecimal", 0x53u }, { "kpdot", 0x53u },
    { "kpenter", RS_EXT(0x1c) }, { "rctrl", RS_EXT(0x1d) }, { "kpdivide", RS_EXT(0x35) }, { "kpslash", RS_EXT(0x35) },
    { "printscreen", RS_EXT(0x37) }, { "prtsc", RS_EXT(0x37) }, { "ralt", RS_EXT(0x38) }, { "altgr", RS_EXT(0x38) },
    { "home", RS_EXT(0x47) }, { "up", RS_EXT(0x48) }, { "pgup", RS_EXT(0x49) }, { "pageup", RS_EXT(0x49) },
    { "left", RS_EXT(0x4b) }, { "right", RS_EXT(0x4d) }, { "end", RS_EXT(0x4f) }, { "down", RS_EXT(0x50) },
    { "pgdn", RS_EXT(0x51) }, { "pagedown", RS_EXT(0x51) }, { "ins", RS_EXT(0x52) }, { "insert", RS_EXT(0x52) },
    { "del", RS_EXT(0x53) }, { "delete", RS_EXT(0x53) }, { "win", RS_EXT(0x5b) }, { "lwin", RS_EXT(0x5b) },
    { "super", RS_EXT(0x5b) }, { "meta", RS_EXT(0x5b) }, { "rwin", RS_EXT(0x5c) }, { "menu", RS_EXT(0x5d) },
    { "apps", RS_EXT(0x5d) },
    /* A Korean guest turns right Alt and right Ctrl into Hangul and Hanja (as the viewer sends them). */
    { "hangul", RS_EXT(0x38) }, { "hanja", RS_EXT(0x1d) },
};

static const uint8_t k_rs_letter_sc[26] = {
    0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
    0x31, 0x18, 0x19, 0x10, 0x13, 0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c,
};

static const uint8_t k_rs_fkey_sc[24] = {
    0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,
    0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x76,
};

uint32_t rs_script_key_code(proven_u8str_view_t name) {
    if (name.size == 0u || name.ptr == nullptr) return 0u;
    if (name.size == 1u) {
        uint8_t c = name.ptr[0];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
        if (c >= 'a' && c <= 'z') return k_rs_letter_sc[c - 'a'];
        if (c >= '1' && c <= '9') return (uint32_t)(0x02u + (c - '1'));
        if (c == '0') return 0x0bu;
    }
    if ((name.ptr[0] == 'f' || name.ptr[0] == 'F') && name.size >= 2u && name.size <= 3u) {
        uint32_t n = 0u;
        bool digits = true;
        for (size_t i = 1u; i < name.size; ++i) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') digits = false;
            else n = n * 10u + (uint32_t)(name.ptr[i] - '0');
        }
        if (digits && n >= 1u && n <= 24u) return k_rs_fkey_sc[n - 1u];
    }
    for (size_t i = 0u; i < sizeof(k_rs_keys) / sizeof(k_rs_keys[0]); ++i) {
        if (proven_u8str_view_eq_ascii_ci(name, proven_u8str_view_from_cstr(k_rs_keys[i].name)) != 0) {
            return k_rs_keys[i].code;
        }
    }
    return 0u;
}

bool rs_script_ascii_key(uint8_t ch, uint32_t *scancode, bool *shift) {
    static const char k_plain[] = "1234567890-=[];'`\\,./";
    static const char k_shifted[] = "!@#$%^&*()_+{}:\"~|<>?";
    static const uint8_t k_sc[] = {
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d,
        0x1a, 0x1b, 0x27, 0x28, 0x29, 0x2b, 0x33, 0x34, 0x35,
    };
    *shift = false;
    if (ch >= 'a' && ch <= 'z') {
        *scancode = k_rs_letter_sc[ch - 'a'];
        return true;
    }
    if (ch >= 'A' && ch <= 'Z') {
        *scancode = k_rs_letter_sc[ch - 'A'];
        *shift = true;
        return true;
    }
    if (ch == ' ') { *scancode = 0x39u; return true; }
    if (ch == '\n') { *scancode = 0x1cu; return true; }
    if (ch == '\t') { *scancode = 0x0fu; return true; }
    for (size_t i = 0u; i < sizeof(k_sc); ++i) {
        if ((uint8_t)k_plain[i] == ch) { *scancode = k_sc[i]; return true; }
        if ((uint8_t)k_shifted[i] == ch) { *scancode = k_sc[i]; *shift = true; return true; }
    }
    return false;
}

/* ---- tokens ---- */

enum { RS_TOK_MAX = 12u };

typedef struct {
    proven_u8str_view_t raw;      /* as written (for a quoted token: without the quotes) */
    bool                quoted;
    bool                escaped;  /* holds a backslash escape: decode with rs_tok_text */
} rs_tok_t;

static void rs_err(char *err, size_t cap, uint32_t line, const char *msg, proven_u8str_view_t what) {
    if (err == nullptr || cap == 0u) return;
    int n = what.size > 0u
        ? snprintf(err, cap, "line %u: %s: %.*s", (unsigned)line, msg, (int)(what.size > 60u ? 60u : what.size), (const char *)what.ptr)
        : snprintf(err, cap, "line %u: %s", (unsigned)line, msg);
    if (n < 0) err[0] = '\0';
}

/* Splits at blanks; "..." is one token (\" \\ \n \t inside). */
static bool rs_tokenize(proven_u8str_view_t s, rs_tok_t *toks, size_t *ntok, const char **why) {
    size_t i = 0u, n = 0u;
    while (i < s.size) {
        uint8_t c = s.ptr[i];
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        /* A comment: "#" first on the line, or "# " later; "#ff8000" is a colour. */
        if (c == '#' && (n == 0u || i + 1u >= s.size || s.ptr[i + 1u] == ' ' || s.ptr[i + 1u] == '\t' ||
                         s.ptr[i + 1u] == '#')) {
            break;
        }
        if (n >= RS_TOK_MAX) { *why = "too many words"; return false; }
        rs_tok_t *t = &toks[n++];
        memset(t, 0, sizeof(*t));
        if (c == '"') {
            size_t start = ++i;
            bool closed = false;
            while (i < s.size) {
                if (s.ptr[i] == '\\' && i + 1u < s.size) { t->escaped = true; i += 2u; continue; }
                if (s.ptr[i] == '"') { closed = true; break; }
                ++i;
            }
            if (!closed) { *why = "a quote is not closed"; return false; }
            t->raw = proven_u8str_view_slice(s, start, i - start);
            t->quoted = true;
            ++i;
            if (i < s.size && s.ptr[i] != ' ' && s.ptr[i] != '\t' && s.ptr[i] != '\r') {
                *why = "text right after a closing quote";
                return false;
            }
            continue;
        }
        size_t start = i;
        while (i < s.size && s.ptr[i] != ' ' && s.ptr[i] != '\t' && s.ptr[i] != '\r') ++i;
        t->raw = proven_u8str_view_slice(s, start, i - start);
    }
    *ntok = n;
    return true;
}

/* The token's text, escapes decoded, into dst (NUL-ended); false if it does not fit. */
static bool rs_tok_text(const rs_tok_t *t, char *dst, size_t cap) {
    size_t o = 0u;
    for (size_t i = 0u; i < t->raw.size; ++i) {
        uint8_t c = t->raw.ptr[i];
        if (t->quoted && c == '\\' && i + 1u < t->raw.size) {
            uint8_t e = t->raw.ptr[++i];
            c = e == 'n' ? '\n' : e == 't' ? '\t' : e;
        }
        if (c == '\0' || o + 1u >= cap) return false;
        dst[o++] = (char)c;
    }
    dst[o] = '\0';
    return true;
}

static bool rs_tok_is(const rs_tok_t *t, const char *word) {
    return !t->quoted && proven_u8str_view_eq_ascii_ci(t->raw, proven_u8str_view_from_cstr(word)) != 0;
}

/* name=value: the value, when the token starts with name= (case ignored). */
static bool rs_tok_named(const rs_tok_t *t, const char *name, proven_u8str_view_t *val) {
    size_t n = strlen(name);
    if (t->quoted || t->raw.size <= n || t->raw.ptr[n] != '=') return false;
    if (proven_u8str_view_eq_ascii_ci(proven_u8str_view_slice(t->raw, 0u, n), proven_u8str_view_from_cstr(name)) == 0) {
        return false;
    }
    *val = proven_u8str_view_slice(t->raw, n + 1u, t->raw.size - n - 1u);
    return true;
}

static bool rs_parse_int(proven_u8str_view_t v, int64_t lo, int64_t hi, int64_t *out) {
    if (v.size == 0u || v.size > 11u) return false;
    size_t i = 0u;
    bool neg = false;
    if (v.ptr[0] == '-' || v.ptr[0] == '+') { neg = v.ptr[0] == '-'; i = 1u; }
    if (i >= v.size) return false;
    int64_t x = 0;
    for (; i < v.size; ++i) {
        if (v.ptr[i] < '0' || v.ptr[i] > '9') return false;
        x = x * 10 + (v.ptr[i] - '0');
    }
    if (neg) x = -x;
    if (x < lo || x > hi) return false;
    *out = x;
    return true;
}

/* 500, 500ms, 2s, 1.5s, 2m: milliseconds; a bare number is milliseconds. */
static bool rs_parse_duration(proven_u8str_view_t v, uint32_t *ms) {
    size_t i = 0u;
    uint64_t whole = 0u, frac = 0u, frac_div = 1u;
    while (i < v.size && v.ptr[i] >= '0' && v.ptr[i] <= '9') {
        whole = whole * 10u + (uint64_t)(v.ptr[i] - '0');
        if (whole > RS_SCRIPT_MS_MAX) return false;
        ++i;
    }
    if (i == 0u) return false;
    if (i < v.size && v.ptr[i] == '.') {
        ++i;
        size_t fs = i;
        while (i < v.size && v.ptr[i] >= '0' && v.ptr[i] <= '9' && i - fs < 3u) {
            frac = frac * 10u + (uint64_t)(v.ptr[i] - '0');
            frac_div *= 10u;
            ++i;
        }
        if (i == fs) return false;
    }
    proven_u8str_view_t unit = proven_u8str_view_slice(v, i, v.size - i);
    uint64_t mul = 0u;
    if (unit.size == 0u || proven_u8str_view_eq_ascii_ci(unit, PROVEN_LIT("ms")) != 0) mul = 1u;
    else if (proven_u8str_view_eq_ascii_ci(unit, PROVEN_LIT("s")) != 0) mul = 1000u;
    else if (proven_u8str_view_eq_ascii_ci(unit, PROVEN_LIT("m")) != 0) mul = 60000u;
    else return false;
    if (mul == 1u && frac_div != 1u) return false;   /* 1.5ms */
    uint64_t total = whole * mul + (frac * mul) / frac_div;
    if (total > RS_SCRIPT_MS_MAX) return false;
    *ms = (uint32_t)total;
    return true;
}

static bool rs_parse_color(proven_u8str_view_t v, uint32_t *rgb) {
    if (v.size != 7u || v.ptr[0] != '#') return false;
    uint32_t x = 0u;
    for (size_t i = 1u; i < 7u; ++i) {
        uint8_t c = v.ptr[i];
        uint32_t d = (c >= '0' && c <= '9') ? (uint32_t)(c - '0')
                   : (c >= 'a' && c <= 'f') ? (uint32_t)(c - 'a' + 10)
                   : (c >= 'A' && c <= 'F') ? (uint32_t)(c - 'A' + 10) : 99u;
        if (d > 15u) return false;
        x = (x << 4) | d;
    }
    *rgb = x;
    return true;
}

static bool rs_parse_button(const rs_tok_t *t, rs_script_button_t *b) {
    if (rs_tok_is(t, "left")) { *b = RS_BTN_LEFT; return true; }
    if (rs_tok_is(t, "right")) { *b = RS_BTN_RIGHT; return true; }
    if (rs_tok_is(t, "middle")) { *b = RS_BTN_MIDDLE; return true; }
    return false;
}

enum { RS_COORD_MAX = 65535 };

static bool rs_coords(const rs_tok_t *t, size_t n, int32_t *out) {
    for (size_t i = 0u; i < n; ++i) {
        int64_t v = 0;
        if (t[i].quoted || !rs_parse_int(t[i].raw, 0, RS_COORD_MAX, &v)) return false;
        out[i] = (int32_t)v;
    }
    return true;
}

static bool rs_point(const rs_tok_t *t, rs_script_cmd_t *c) {
    int32_t v[2];
    if (!rs_coords(t, 2u, v)) return false;
    c->x = v[0]; c->y = v[1];
    return true;
}

static bool rs_rect(const rs_tok_t *t, rs_script_cmd_t *c) {
    int32_t v[4];
    if (!rs_coords(t, 4u, v) || v[2] <= 0 || v[3] <= 0) return false;
    c->x = v[0]; c->y = v[1]; c->w = v[2]; c->h = v[3];
    c->has_rect = true;
    return true;
}

/* Takes trailing name=value tokens it knows (timeout, tol, ca); returns how many positional are left. */
static bool rs_named_tail(rs_tok_t *t, size_t *n, rs_script_cmd_t *c, bool allow_tol, bool allow_ca, const char **why) {
    while (*n > 0u) {
        proven_u8str_view_t v = { 0 };
        rs_tok_t *last = &t[*n - 1u];
        if (rs_tok_named(last, "timeout", &v)) {
            if (!rs_parse_duration(v, &c->timeout_ms)) { *why = "a bad timeout"; return false; }
        } else if (allow_tol && rs_tok_named(last, "tol", &v)) {
            int64_t x = 0;
            if (!rs_parse_int(v, 0, 255, &x)) { *why = "tol must be 0 to 255"; return false; }
            c->tolerance = (uint32_t)x;
        } else if (allow_ca && rs_tok_named(last, "ca", &v)) {
            rs_tok_t ct = { .raw = v };
            if (!rs_tok_text(&ct, c->ca, sizeof(c->ca))) { *why = "the CA path is too long"; return false; }
        } else {
            break;
        }
        *n -= 1u;
    }
    return true;
}

static bool rs_chord(const rs_tok_t *t, rs_script_cmd_t *c, bool single, const char **why) {
    proven_u8str_view_t s = t->raw;
    size_t start = 0u;
    c->nkeys = 0u;
    for (size_t i = 0u; i <= s.size; ++i) {
        if (i < s.size && !(s.ptr[i] == '+' && i > start)) continue;
        proven_u8str_view_t name = proven_u8str_view_slice(s, start, i - start);
        uint32_t code = rs_script_key_code(name);
        if (code == 0u) { *why = "unknown key"; return false; }
        if (c->nkeys >= RS_SCRIPT_KEYS_MAX) { *why = "too many keys in one chord"; return false; }
        c->keys[c->nkeys++] = code;
        start = i + 1u;
    }
    if (single && c->nkeys != 1u) { *why = "one key only"; return false; }
    return c->nkeys > 0u;
}

typedef struct {
    const char   *name;
    rs_cmd_kind_t kind;
} rs_cmd_name_t;

static const rs_cmd_name_t k_rs_cmds[] = {
    { "connect", RS_CMD_CONNECT }, { "disconnect", RS_CMD_DISCONNECT }, { "wait-display", RS_CMD_WAIT_DISPLAY },
    { "sleep", RS_CMD_SLEEP }, { "key", RS_CMD_KEY }, { "key-down", RS_CMD_KEY_DOWN }, { "key-up", RS_CMD_KEY_UP },
    { "type", RS_CMD_TYPE }, { "move", RS_CMD_MOUSE_MOVE }, { "click", RS_CMD_CLICK },
    { "double-click", RS_CMD_DOUBLE_CLICK }, { "drag", RS_CMD_DRAG }, { "wheel", RS_CMD_WHEEL },
    { "shot", RS_CMD_SHOT }, { "wait-change", RS_CMD_WAIT_CHANGE }, { "wait-still", RS_CMD_WAIT_STILL },
    { "wait-pixel", RS_CMD_WAIT_PIXEL }, { "resolution", RS_CMD_RESOLUTION }, { "print", RS_CMD_PRINT },
    { "clip-set", RS_CMD_CLIP_SET }, { "clip-get", RS_CMD_CLIP_GET }, { "upload", RS_CMD_UPLOAD },
    { "status", RS_CMD_STATUS }, { "audio-stat", RS_CMD_AUDIO_STAT }, { "audio-wav", RS_CMD_AUDIO_WAV },
    { "record-start", RS_CMD_RECORD_START }, { "record-stop", RS_CMD_RECORD_STOP },
};

const char *rs_script_cmd_name(rs_cmd_kind_t kind) {
    if (kind == RS_CMD_MOUSE_MOVE) return "move";
    for (size_t i = 0u; i < sizeof(k_rs_cmds) / sizeof(k_rs_cmds[0]); ++i) {
        if (k_rs_cmds[i].kind == kind) return k_rs_cmds[i].name;
    }
    return "none";
}

static bool rs_parse_cmd(rs_tok_t *t, size_t n, rs_script_cmd_t *c, const char **why) {
    rs_tok_t *a = t + 1;
    size_t na = n - 1u;
    switch (c->kind) {
    case RS_CMD_CONNECT: {
        if (!rs_named_tail(a, &na, c, false, true, why)) return false;
        if (na == 1u && rs_tok_text(&a[0], c->text, sizeof(c->text)) && strstr(c->text, "://") != nullptr) {
            bool tls = false;
            if (!rs_ws_url_ok(proven_u8str_view_from_cstr(c->text), &tls)) {
                *why = "a URL must be ws://host[:port][/path] or wss://..., without a user name or password";
                return false;
            }
            if (!tls && c->ca[0] != '\0') { *why = "ca= needs wss"; return false; }
            c->ws = true;
            c->tls = tls ? RS_TLS_ON : RS_TLS_OFF;
            return true;
        }
        if (na == 1u) {
            if (c->ca[0] != '\0') { *why = "ca= goes with a host and port, not a profile"; return false; }
            if (!rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0') { *why = "a bad profile name"; return false; }
            return true;
        }
        if (na < 2u || na > 3u) { *why = "connect <profile> or connect <host> <port> [tls|plain] [ca=<pem>]"; return false; }
        int64_t port = 0;
        if (!rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0') { *why = "a bad host"; return false; }
        if (a[1].quoted || !rs_parse_int(a[1].raw, 1, 65535, &port)) { *why = "the port must be 1 to 65535"; return false; }
        c->port = (uint16_t)port;
        if (na == 3u) {
            if (rs_tok_is(&a[2], "tls")) c->tls = RS_TLS_ON;
            else if (rs_tok_is(&a[2], "plain")) c->tls = RS_TLS_OFF;
            else { *why = "tls or plain"; return false; }
        }
        if (c->tls == RS_TLS_OFF && c->ca[0] != '\0') { *why = "ca= needs tls"; return false; }
        return true;
    }
    case RS_CMD_DISCONNECT:
    case RS_CMD_STATUS:
    case RS_CMD_AUDIO_STAT:
        if (na != 0u) { *why = "this command takes nothing"; return false; }
        return true;
    case RS_CMD_CLIP_GET:
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na != 0u) { *why = "clip-get [timeout=<duration>]"; return false; }
        return true;
    case RS_CMD_UPLOAD:
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na != 1u || !rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0') {
            *why = "upload <file> [timeout=<duration>]";
            return false;
        }
        return true;
    case RS_CMD_AUDIO_WAV:
        if (na != 2u || !rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0' || a[1].quoted ||
            !rs_parse_duration(a[1].raw, &c->ms) || c->ms == 0u) {
            *why = "audio-wav <file.wav> <duration>";
            return false;
        }
        return true;
    case RS_CMD_RECORD_START: {
        proven_u8str_view_t v = { 0 };
        int64_t fps = RS_REC_FPS_DEFAULT;
        if (na > 1u && rs_tok_named(&a[na - 1u], "fps", &v)) {
            if (!rs_parse_int(v, 1, RS_REC_FPS_MAX, &fps)) { *why = "fps must be 1 to 30"; return false; }
            --na;
        }
        c->fps = (uint32_t)fps;
        if ((na != 1u && na != 5u) || !rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0') {
            *why = "record-start <file.mp4> [X Y W H] [fps=N]";
            return false;
        }
        if (na == 5u && !rs_rect(a + 1, c)) { *why = "a bad region: X Y W H, W and H above 0"; return false; }
        return true;
    }
    case RS_CMD_RECORD_STOP:
        c->timeout_ms = RS_SCRIPT_RECORD_STOP_MS;
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na != 0u) { *why = "record-stop [timeout=<duration>]"; return false; }
        return true;
    case RS_CMD_WAIT_DISPLAY:
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na != 0u) { *why = "wait-display [timeout=<duration>]"; return false; }
        return true;
    case RS_CMD_SLEEP:
        if (na != 1u || a[0].quoted || !rs_parse_duration(a[0].raw, &c->ms)) { *why = "sleep <duration> (500ms, 2s, 1m; at most 1 hour)"; return false; }
        return true;
    case RS_CMD_KEY:
    case RS_CMD_KEY_DOWN:
    case RS_CMD_KEY_UP:
        if (na != 1u || a[0].quoted) { *why = "a key name or chord like ctrl+alt+del"; return false; }
        return rs_chord(&a[0], c, c->kind != RS_CMD_KEY, why);
    case RS_CMD_TYPE:
    case RS_CMD_PRINT:
    case RS_CMD_CLIP_SET:
        if (na != 1u) { *why = "one quoted text, like \"hello world\""; return false; }
        if (!rs_tok_text(&a[0], c->text, sizeof(c->text))) { *why = "the text is too long"; return false; }
        if (c->kind == RS_CMD_CLIP_SET &&
            (c->text[0] == '\0' || !proven_is_ok(proven_utf8_validate(proven_u8str_view_from_cstr(c->text), nullptr)))) {
            *why = "the text must be UTF-8 and not empty";
            return false;
        }
        if (c->kind == RS_CMD_TYPE) {
            for (size_t i = 0u; c->text[i] != '\0'; ++i) {
                uint32_t sc = 0u;
                bool sh = false;
                if (!rs_script_ascii_key((uint8_t)c->text[i], &sc, &sh)) {
                    *why = "type takes printable ASCII for a US keyboard layout";
                    return false;
                }
            }
        }
        return true;
    case RS_CMD_MOUSE_MOVE:
        if (na == 3u && rs_tok_is(&a[0], "move")) { ++a; --na; }
        if (na != 2u || !rs_point(a, c)) { *why = "move X Y"; return false; }
        return true;
    case RS_CMD_CLICK:
    case RS_CMD_DOUBLE_CLICK:
    case RS_CMD_DRAG: {
        c->button = RS_BTN_LEFT;
        if (na >= 1u && rs_parse_button(&a[0], &c->button)) { ++a; --na; }
        if (c->kind == RS_CMD_DRAG) {
            int32_t v[4];
            if (na != 4u || !rs_coords(a, 4u, v)) { *why = "drag [left|right|middle] X1 Y1 X2 Y2"; return false; }
            c->x = v[0]; c->y = v[1]; c->x2 = v[2]; c->y2 = v[3];
            return true;
        }
        if (na != 2u || !rs_point(a, c)) { *why = "click [left|right|middle] X Y"; return false; }
        return true;
    }
    case RS_CMD_WHEEL: {
        int64_t v = 0;
        if ((na != 1u && na != 3u) || a[0].quoted || !rs_parse_int(a[0].raw, -100, 100, &v) || v == 0) {
            *why = "wheel N [X Y] (N from -100 to 100, not 0; negative scrolls up)";
            return false;
        }
        c->wheel = (int32_t)v;
        if (na == 3u) {
            if (!rs_point(a + 1, c)) { *why = "wheel N [X Y]"; return false; }
            c->has_pos = true;
        }
        return true;
    }
    case RS_CMD_SHOT:
        if ((na != 1u && na != 5u) || !rs_tok_text(&a[0], c->text, sizeof(c->text)) || c->text[0] == '\0') {
            *why = "shot <file.png> [X Y W H]";
            return false;
        }
        if (na == 5u && !rs_rect(a + 1, c)) { *why = "a bad region: X Y W H, W and H above 0"; return false; }
        return true;
    case RS_CMD_WAIT_CHANGE:
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na == 4u && rs_rect(a, c)) return true;
        if (na != 0u) { *why = "wait-change [X Y W H] [timeout=<duration>]"; return false; }
        return true;
    case RS_CMD_WAIT_STILL:
        if (!rs_named_tail(a, &na, c, false, false, why)) return false;
        if (na == 5u && rs_rect(a, c)) { a += 4; na = 1u; }
        if (na != 1u || a[0].quoted || !rs_parse_duration(a[0].raw, &c->ms) || c->ms == 0u) {
            *why = "wait-still [X Y W H] <duration> [timeout=<duration>]";
            return false;
        }
        return true;
    case RS_CMD_WAIT_PIXEL:
        if (!rs_named_tail(a, &na, c, true, false, why)) return false;
        if (na != 3u || !rs_point(a, c) || a[2].quoted || !rs_parse_color(a[2].raw, &c->rgb)) {
            *why = "wait-pixel X Y #rrggbb [tol=N] [timeout=<duration>]";
            return false;
        }
        return true;
    case RS_CMD_RESOLUTION: {
        int32_t v[2];
        if (na != 2u || !rs_coords(a, 2u, v) || v[0] < 320 || v[1] < 200 || v[0] > 16384 || v[1] > 16384) {
            *why = "resolution W H (320x200 to 16384x16384)";
            return false;
        }
        c->w = v[0];
        c->h = v[1];
        return true;
    }
    default:
        *why = "unknown command";
        return false;
    }
}

proven_err_t rs_script_parse_line(
    proven_u8str_view_t line, uint32_t lineno, rs_script_cmd_t *out, char *err, size_t err_cap) {
    if (out == nullptr || (line.size > 0u && line.ptr == nullptr)) return PROVEN_ERR_INVALID_ARG;
    if (err != nullptr && err_cap > 0u) err[0] = '\0';
    memset(out, 0, sizeof(*out));
    out->line = lineno;
    out->timeout_ms = RS_SCRIPT_TIMEOUT_DEFAULT_MS;
    out->tolerance = 0u;
    if (line.size > 0u && memchr(line.ptr, '\0', line.size) != nullptr) {
        rs_err(err, err_cap, lineno, "a NUL byte", (proven_u8str_view_t){ 0 });
        return PROVEN_ERR_INVALID_FORMAT;
    }
    rs_tok_t toks[RS_TOK_MAX];
    size_t n = 0u;
    const char *why = nullptr;
    if (!rs_tokenize(line, toks, &n, &why)) {
        rs_err(err, err_cap, lineno, why, (proven_u8str_view_t){ 0 });
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (n == 0u) return PROVEN_OK;   /* blank or a comment */
    out->kind = RS_CMD_NONE;
    if (!toks[0].quoted && proven_u8str_view_eq_ascii_ci(toks[0].raw, PROVEN_LIT("mouse")) != 0) {
        out->kind = RS_CMD_MOUSE_MOVE;
    }
    for (size_t i = 0u; out->kind == RS_CMD_NONE && i < sizeof(k_rs_cmds) / sizeof(k_rs_cmds[0]); ++i) {
        if (rs_tok_is(&toks[0], k_rs_cmds[i].name)) out->kind = k_rs_cmds[i].kind;
    }
    if (out->kind == RS_CMD_NONE) {
        rs_err(err, err_cap, lineno, "unknown command", toks[0].raw);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (out->kind == RS_CMD_MOUSE_MOVE && rs_tok_is(&toks[0], "mouse")) {
        if (n < 2u || !rs_tok_is(&toks[1], "move")) {
            rs_err(err, err_cap, lineno, "mouse move X Y", (proven_u8str_view_t){ 0 });
            out->kind = RS_CMD_NONE;
            return PROVEN_ERR_INVALID_FORMAT;
        }
    }
    if (!rs_parse_cmd(toks, n, out, &why)) {
        rs_err(err, err_cap, lineno, why != nullptr ? why : "bad arguments", (proven_u8str_view_t){ 0 });
        rs_script_cmd_t keep_line = { .line = lineno };
        *out = keep_line;
        return PROVEN_ERR_INVALID_FORMAT;
    }
    return PROVEN_OK;
}

proven_err_t rs_script_json_escape(proven_allocator_t alloc, proven_u8str_t *out, proven_u8str_view_t s) {
    proven_err_t err = PROVEN_OK;
    size_t start = 0u;
    for (size_t i = 0u; proven_is_ok(err) && i <= s.size; ++i) {
        uint8_t c = i < s.size ? s.ptr[i] : 0u;
        bool special = i < s.size && (c == '"' || c == '\\' || c < 0x20u || c == 0x7fu);
        if (!special && i < s.size) continue;
        if (i > start) err = proven_u8str_append_grow(alloc, out, proven_u8str_view_slice(s, start, i - start));
        if (!proven_is_ok(err) || i == s.size) break;
        char esc[8];
        if (c == '"') memcpy(esc, "\\\"", 3u);
        else if (c == '\\') memcpy(esc, "\\\\", 3u);
        else if (c == '\n') memcpy(esc, "\\n", 3u);
        else if (c == '\t') memcpy(esc, "\\t", 3u);
        else if (c == '\r') memcpy(esc, "\\r", 3u);
        else snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
        err = proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(esc));
        start = i + 1u;
    }
    return err;
}

/* ---- screen checks ---- */

bool rs_script_region(const rs_script_cmd_t *c, uint32_t screen_w, uint32_t screen_h,
                      uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) {
    if (c == nullptr || x == nullptr || y == nullptr || w == nullptr || h == nullptr) return false;
    if (screen_w == 0u || screen_h == 0u) return false;
    if (!c->has_rect) {
        *x = 0u; *y = 0u; *w = screen_w; *h = screen_h;
        return true;
    }
    if (c->x < 0 || c->y < 0 || c->w <= 0 || c->h <= 0) return false;
    uint64_t rx = (uint64_t)c->x, ry = (uint64_t)c->y, rw = (uint64_t)c->w, rh = (uint64_t)c->h;
    if (rx + rw > screen_w || ry + rh > screen_h) return false;
    *x = (uint32_t)rx; *y = (uint32_t)ry; *w = (uint32_t)rw; *h = (uint32_t)rh;
    return true;
}

uint64_t rs_script_region_hash(const uint8_t *pixels, size_t stride,
                               uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint64_t hv = 0xcbf29ce484222325ull;
    if (pixels == nullptr) return hv;
    for (uint32_t row = 0u; row < h; ++row) {
        const uint8_t *p = pixels + (size_t)(y + row) * stride + (size_t)x * 4u;
        for (uint32_t col = 0u; col < w; ++col, p += 4) {
            hv = (hv ^ p[0]) * 0x100000001b3ull;
            hv = (hv ^ p[1]) * 0x100000001b3ull;
            hv = (hv ^ p[2]) * 0x100000001b3ull;
        }
    }
    return hv;
}

static uint32_t rs_absdiff(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }

bool rs_script_pixel_match(const uint8_t bgrx[4], uint32_t rgb, uint32_t tolerance) {
    if (bgrx == nullptr) return false;
    return rs_absdiff(bgrx[2], (rgb >> 16) & 0xffu) <= tolerance &&
           rs_absdiff(bgrx[1], (rgb >> 8) & 0xffu) <= tolerance &&
           rs_absdiff(bgrx[0], rgb & 0xffu) <= tolerance;
}
