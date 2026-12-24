/* SPDX-License-Identifier: MIT */
/* rubraspice-cli script language and PNG writer (plan script-runner, R6.1, T034). */
#include "test_script.h"

#include "rs_png.h"
#include "rs_script.h"

#include "proven/deflate.h"
#include "proven/hash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCR_ASSERT(expr)                                                          \
    do {                                                                          \
        if (!(expr)) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);     \
            return 1;                                                             \
        }                                                                         \
    } while (0)

static rs_script_cmd_t g_cmd;
static char g_err[RS_SCRIPT_ERR_CAP];

static proven_err_t scr_parse(const char *s) {
    return rs_script_parse_line((proven_u8str_view_t){ .ptr = (const uint8_t *)s, .size = strlen(s) }, 7u, &g_cmd,
                                g_err, sizeof(g_err));
}

static bool scr_ok(const char *s, rs_cmd_kind_t kind) {
    proven_err_t e = scr_parse(s);
    if (e != PROVEN_OK || g_cmd.kind != kind) {
        fprintf(stderr, "  parse \"%s\": err=%d kind=%d (%s)\n", s, (int)e, (int)g_cmd.kind, g_err);
        return false;
    }
    return true;
}

static bool scr_bad(const char *s) {
    proven_err_t e = scr_parse(s);
    if (e != PROVEN_ERR_INVALID_FORMAT || strncmp(g_err, "line 7: ", 8u) != 0 || g_cmd.kind != RS_CMD_NONE) {
        fprintf(stderr, "  \"%s\" should be refused: err=%d kind=%d msg=%s\n", s, (int)e, (int)g_cmd.kind, g_err);
        return false;
    }
    return true;
}

static uint32_t scr_key(const char *n) {
    return rs_script_key_code(proven_u8str_view_from_cstr(n));
}

static int test_script_parse(void) {
    /* Blank and comments. */
    SCR_ASSERT(scr_ok("", RS_CMD_NONE));
    SCR_ASSERT(scr_ok("   # a comment", RS_CMD_NONE));
    SCR_ASSERT(scr_ok("\t\r", RS_CMD_NONE));

    SCR_ASSERT(scr_ok("connect office-vm", RS_CMD_CONNECT) && strcmp(g_cmd.text, "office-vm") == 0 && g_cmd.port == 0u);
    SCR_ASSERT(scr_ok("connect \"my vm\"  # by profile", RS_CMD_CONNECT) && strcmp(g_cmd.text, "my vm") == 0);
    SCR_ASSERT(scr_ok("CONNECT 10.0.0.5 5900", RS_CMD_CONNECT) && strcmp(g_cmd.text, "10.0.0.5") == 0 &&
               g_cmd.port == 5900u && g_cmd.tls == RS_TLS_DEFAULT);
    SCR_ASSERT(scr_ok("connect host.example 5901 tls ca=/etc/ca.pem", RS_CMD_CONNECT) && g_cmd.tls == RS_TLS_ON &&
               strcmp(g_cmd.ca, "/etc/ca.pem") == 0);
    SCR_ASSERT(scr_ok("connect h 1 plain", RS_CMD_CONNECT) && g_cmd.tls == RS_TLS_OFF);
    SCR_ASSERT(scr_bad("connect"));
    SCR_ASSERT(scr_bad("connect h 0"));
    SCR_ASSERT(scr_bad("connect h 65536"));
    SCR_ASSERT(scr_bad("connect h 5900 maybe"));
    SCR_ASSERT(scr_bad("connect h 5900 plain ca=/x"));
    SCR_ASSERT(scr_bad("connect prof ca=/x"));
    SCR_ASSERT(scr_bad("connect a b c d"));

    SCR_ASSERT(scr_ok("disconnect", RS_CMD_DISCONNECT));
    SCR_ASSERT(scr_bad("disconnect now"));
    SCR_ASSERT(scr_ok("wait-display", RS_CMD_WAIT_DISPLAY) && g_cmd.timeout_ms == RS_SCRIPT_TIMEOUT_DEFAULT_MS);
    SCR_ASSERT(scr_ok("wait-display timeout=30s", RS_CMD_WAIT_DISPLAY) && g_cmd.timeout_ms == 30000u);

    SCR_ASSERT(scr_ok("sleep 500", RS_CMD_SLEEP) && g_cmd.ms == 500u);
    SCR_ASSERT(scr_ok("sleep 250ms", RS_CMD_SLEEP) && g_cmd.ms == 250u);
    SCR_ASSERT(scr_ok("sleep 1.5s", RS_CMD_SLEEP) && g_cmd.ms == 1500u);
    SCR_ASSERT(scr_ok("sleep 2m", RS_CMD_SLEEP) && g_cmd.ms == 120000u);
    SCR_ASSERT(scr_ok("sleep 60m", RS_CMD_SLEEP) && g_cmd.ms == RS_SCRIPT_MS_MAX);
    SCR_ASSERT(scr_bad("sleep 61m"));
    SCR_ASSERT(scr_bad("sleep 1.5ms"));
    SCR_ASSERT(scr_bad("sleep -1"));
    SCR_ASSERT(scr_bad("sleep 2h"));
    SCR_ASSERT(scr_bad("sleep"));
    SCR_ASSERT(scr_bad("sleep \"5\""));

    SCR_ASSERT(scr_ok("key ctrl+alt+del", RS_CMD_KEY) && g_cmd.nkeys == 3u && g_cmd.keys[0] == 0x1du &&
               g_cmd.keys[1] == 0x38u && g_cmd.keys[2] == 0x53e0u);
    SCR_ASSERT(scr_ok("key Enter", RS_CMD_KEY) && g_cmd.nkeys == 1u && g_cmd.keys[0] == 0x1cu);
    SCR_ASSERT(scr_ok("key-down shift", RS_CMD_KEY_DOWN) && g_cmd.keys[0] == 0x2au);
    SCR_ASSERT(scr_ok("key-up rshift", RS_CMD_KEY_UP) && g_cmd.keys[0] == 0x36u);
    SCR_ASSERT(scr_bad("key-down ctrl+c"));
    SCR_ASSERT(scr_bad("key ctrl+nosuchkey"));
    SCR_ASSERT(scr_bad("key a+b+c+d+e+f+g+h+i"));
    SCR_ASSERT(scr_bad("key"));
    SCR_ASSERT(scr_bad("key \"a\""));

    SCR_ASSERT(scr_ok("type \"Hello, World! 1+1=2\"", RS_CMD_TYPE) && strcmp(g_cmd.text, "Hello, World! 1+1=2") == 0);
    SCR_ASSERT(scr_ok("type \"say \\\"hi\\\"\\n\"", RS_CMD_TYPE) && strcmp(g_cmd.text, "say \"hi\"\n") == 0);
    SCR_ASSERT(scr_ok("type \"# not a comment\"", RS_CMD_TYPE) && strcmp(g_cmd.text, "# not a comment") == 0);
    SCR_ASSERT(scr_ok("type word", RS_CMD_TYPE) && strcmp(g_cmd.text, "word") == 0);
    SCR_ASSERT(scr_bad("type \"\xed\x95\x9c\""));   /* Hangul: not on a US layout */
    SCR_ASSERT(scr_bad("type \"open"));
    SCR_ASSERT(scr_bad("type \"a\"b"));
    SCR_ASSERT(scr_bad("type two words"));
    SCR_ASSERT(scr_ok("print \"step 3\"", RS_CMD_PRINT) && strcmp(g_cmd.text, "step 3") == 0);

    SCR_ASSERT(scr_ok("move 10 20", RS_CMD_MOUSE_MOVE) && g_cmd.x == 10 && g_cmd.y == 20);
    SCR_ASSERT(scr_ok("mouse move 0 65535", RS_CMD_MOUSE_MOVE) && g_cmd.y == 65535);
    SCR_ASSERT(scr_bad("mouse 1 2"));
    SCR_ASSERT(scr_bad("move -1 2"));
    SCR_ASSERT(scr_bad("move 1 65536"));
    SCR_ASSERT(scr_ok("click 5 6", RS_CMD_CLICK) && g_cmd.button == RS_BTN_LEFT && g_cmd.x == 5 && g_cmd.y == 6);
    SCR_ASSERT(scr_ok("click right 5 6", RS_CMD_CLICK) && g_cmd.button == RS_BTN_RIGHT);
    SCR_ASSERT(scr_ok("double-click middle 1 1", RS_CMD_DOUBLE_CLICK) && g_cmd.button == RS_BTN_MIDDLE);
    SCR_ASSERT(scr_ok("drag 1 2 3 4", RS_CMD_DRAG) && g_cmd.x2 == 3 && g_cmd.y2 == 4);
    SCR_ASSERT(scr_bad("click up 1 2"));
    SCR_ASSERT(scr_bad("drag 1 2 3"));
    SCR_ASSERT(scr_ok("wheel -3", RS_CMD_WHEEL) && g_cmd.wheel == -3 && !g_cmd.has_pos);
    SCR_ASSERT(scr_ok("wheel 2 100 200", RS_CMD_WHEEL) && g_cmd.has_pos && g_cmd.x == 100);
    SCR_ASSERT(scr_bad("wheel 0"));
    SCR_ASSERT(scr_bad("wheel 101"));

    SCR_ASSERT(scr_ok("shot screen.png", RS_CMD_SHOT) && strcmp(g_cmd.text, "screen.png") == 0 && !g_cmd.has_rect);
    SCR_ASSERT(scr_ok("shot \"out dir/a.png\" 10 20 30 40", RS_CMD_SHOT) && g_cmd.has_rect && g_cmd.w == 30 && g_cmd.h == 40);
    SCR_ASSERT(scr_bad("shot a.png 1 2 0 4"));
    SCR_ASSERT(scr_bad("shot a.png 1 2 3"));
    SCR_ASSERT(scr_bad("shot"));

    SCR_ASSERT(scr_ok("wait-change", RS_CMD_WAIT_CHANGE) && !g_cmd.has_rect);
    SCR_ASSERT(scr_ok("wait-change 0 0 100 50 timeout=3s", RS_CMD_WAIT_CHANGE) && g_cmd.has_rect && g_cmd.timeout_ms == 3000u);
    SCR_ASSERT(scr_bad("wait-change 3s"));
    SCR_ASSERT(scr_bad("wait-change timeout=forever"));
    SCR_ASSERT(scr_ok("wait-still 1s", RS_CMD_WAIT_STILL) && g_cmd.ms == 1000u && !g_cmd.has_rect);
    SCR_ASSERT(scr_ok("wait-still 0 0 10 10 500ms timeout=20s", RS_CMD_WAIT_STILL) && g_cmd.ms == 500u &&
               g_cmd.has_rect && g_cmd.timeout_ms == 20000u);
    SCR_ASSERT(scr_bad("wait-still 0ms"));
    SCR_ASSERT(scr_bad("wait-still"));
    SCR_ASSERT(scr_ok("wait-pixel 3 4 #FF8000", RS_CMD_WAIT_PIXEL) && g_cmd.rgb == 0xff8000u && g_cmd.tolerance == 0u);
    SCR_ASSERT(scr_ok("wait-pixel 3 4 #00ff00 tol=12 timeout=1m", RS_CMD_WAIT_PIXEL) && g_cmd.tolerance == 12u &&
               g_cmd.timeout_ms == 60000u);
    SCR_ASSERT(scr_bad("wait-pixel 3 4 #00ff0"));
    SCR_ASSERT(scr_bad("wait-pixel 3 4 00ff00"));
    SCR_ASSERT(scr_bad("wait-pixel 3 4 #00ff00 tol=256"));
    SCR_ASSERT(scr_ok("resolution 1920 1080", RS_CMD_RESOLUTION) && g_cmd.w == 1920 && g_cmd.h == 1080);
    SCR_ASSERT(scr_bad("resolution 100 100"));

    SCR_ASSERT(scr_bad("launch-missiles"));
    SCR_ASSERT(scr_bad("\"connect\" x"));
    SCR_ASSERT(scr_bad("a b c d e f g h i j k l m"));
    {
        const char nul[] = "sleep 1\0 0";
        SCR_ASSERT(rs_script_parse_line((proven_u8str_view_t){ .ptr = (const uint8_t *)nul, .size = sizeof(nul) - 1u },
                                        7u, &g_cmd, g_err, sizeof(g_err)) == PROVEN_ERR_INVALID_FORMAT);
    }
    /* Text exactly at the cap fits; one more does not. */
    {
        char *big = malloc(RS_SCRIPT_TEXT_CAP + 16u);
        SCR_ASSERT(big != nullptr);
        memcpy(big, "type \"", 6u);
        memset(big + 6, 'x', RS_SCRIPT_TEXT_CAP - 1u);
        memcpy(big + 6 + RS_SCRIPT_TEXT_CAP - 1u, "\"", 2u);
        bool fits = scr_ok(big, RS_CMD_TYPE) && strlen(g_cmd.text) == RS_SCRIPT_TEXT_CAP - 1u;
        memset(big + 6, 'x', RS_SCRIPT_TEXT_CAP);
        memcpy(big + 6 + RS_SCRIPT_TEXT_CAP, "\"", 2u);
        bool over = scr_bad(big);
        free(big);
        SCR_ASSERT(fits && over);
    }
    return 0;
}

static int test_script_vm_commands(void) {
    SCR_ASSERT(scr_ok("connect ws://h:5959/websockify", RS_CMD_CONNECT) && g_cmd.ws && g_cmd.tls == RS_TLS_OFF && g_cmd.port == 0u);
    SCR_ASSERT(scr_ok("connect WSS://h ca=/x/ca.pem", RS_CMD_CONNECT) && g_cmd.ws && g_cmd.tls == RS_TLS_ON && strcmp(g_cmd.ca, "/x/ca.pem") == 0);
    SCR_ASSERT(scr_bad("connect ws://user:pw@h/") && scr_bad("connect http://h/") && scr_bad("connect ws://h ca=x"));
    SCR_ASSERT(scr_ok("connect myvm", RS_CMD_CONNECT) && !g_cmd.ws);
    SCR_ASSERT(scr_ok("clip-set \"한글 \\n x\"", RS_CMD_CLIP_SET) && strcmp(g_cmd.text, "한글 \n x") == 0);
    SCR_ASSERT(scr_bad("clip-set") && scr_bad("clip-set \"\"") && scr_bad("clip-set \"\xff\""));
    SCR_ASSERT(scr_ok("clip-get", RS_CMD_CLIP_GET) && scr_ok("clip-get timeout=2s", RS_CMD_CLIP_GET) && g_cmd.timeout_ms == 2000u);
    SCR_ASSERT(scr_ok("upload \"/a b/c.txt\" timeout=1m", RS_CMD_UPLOAD) && strcmp(g_cmd.text, "/a b/c.txt") == 0 && g_cmd.timeout_ms == 60000u);
    SCR_ASSERT(scr_bad("upload") && scr_bad("upload a b") && scr_bad("clip-get x"));
    SCR_ASSERT(scr_ok("status", RS_CMD_STATUS) && scr_ok("audio-stat", RS_CMD_AUDIO_STAT) && scr_bad("status now"));
    SCR_ASSERT(scr_ok("audio-wav o.wav 3s", RS_CMD_AUDIO_WAV) && g_cmd.ms == 3000u && strcmp(g_cmd.text, "o.wav") == 0);
    SCR_ASSERT(scr_bad("audio-wav o.wav") && scr_bad("audio-wav o.wav 0") && scr_bad("audio-wav o.wav 2h"));
    SCR_ASSERT(scr_ok("record-start o.mp4", RS_CMD_RECORD_START) && g_cmd.fps == 15u && !g_cmd.has_rect && strcmp(g_cmd.text, "o.mp4") == 0);
    SCR_ASSERT(scr_ok("record-start \"a b.mp4\" 1 2 30 40 fps=30", RS_CMD_RECORD_START) && g_cmd.fps == 30u && g_cmd.has_rect &&
               g_cmd.x == 1 && g_cmd.y == 2 && g_cmd.w == 30 && g_cmd.h == 40);
    SCR_ASSERT(scr_bad("record-start") && scr_bad("record-start fps=5 x y") && scr_bad("record-start o.mp4 fps=0") &&
               scr_bad("record-start o.mp4 fps=31") && scr_bad("record-start o.mp4 1 2 0 4") && scr_bad("record-start o.mp4 1 2 3"));
    SCR_ASSERT(scr_ok("record-stop", RS_CMD_RECORD_STOP) && g_cmd.timeout_ms == 60000u);
    SCR_ASSERT(scr_ok("record-stop timeout=5s", RS_CMD_RECORD_STOP) && g_cmd.timeout_ms == 5000u && scr_bad("record-stop x"));
    return 0;
}

static int test_script_keys(void) {
    SCR_ASSERT(scr_key("a") == 0x1eu && scr_key("Z") == 0x2cu && scr_key("q") == 0x10u && scr_key("m") == 0x32u);
    SCR_ASSERT(scr_key("1") == 0x02u && scr_key("9") == 0x0au && scr_key("0") == 0x0bu);
    SCR_ASSERT(scr_key("f1") == 0x3bu && scr_key("F10") == 0x44u && scr_key("f11") == 0x57u && scr_key("f12") == 0x58u &&
               scr_key("f13") == 0x64u && scr_key("f24") == 0x76u);
    SCR_ASSERT(scr_key("f0") == 0u && scr_key("f25") == 0u && scr_key("fx") == 0u);
    SCR_ASSERT(scr_key("del") == 0x53e0u && scr_key("kpdot") == 0x53u);   /* extended vs keypad */
    SCR_ASSERT(scr_key("enter") == 0x1cu && scr_key("kpenter") == 0x1ce0u);
    SCR_ASSERT(scr_key("hangul") == 0x38e0u && scr_key("hanja") == 0x1de0u);   /* as the viewer sends them */
    SCR_ASSERT(scr_key("win") == 0x5be0u && scr_key("menu") == 0x5de0u && scr_key("printscreen") == 0x37e0u);
    SCR_ASSERT(scr_key("") == 0u && scr_key("nosuch") == 0u && scr_key("ctrl ") == 0u);

    /* Every printable ASCII character types, and no two share a key and Shift state. */
    uint32_t seen[128] = { 0 };
    for (uint8_t c = 0x20u; c < 0x7fu; ++c) {
        uint32_t sc = 0u;
        bool sh = false;
        SCR_ASSERT(rs_script_ascii_key(c, &sc, &sh));
        uint32_t id = sc * 2u + (sh ? 1u : 0u);
        for (uint8_t d = 0x20u; d < c; ++d) SCR_ASSERT(seen[d] != id);
        seen[c] = id;
    }
    uint32_t sc = 0u;
    bool sh = false;
    SCR_ASSERT(rs_script_ascii_key('A', &sc, &sh) && sc == 0x1eu && sh);
    SCR_ASSERT(rs_script_ascii_key('a', &sc, &sh) && sc == 0x1eu && !sh);
    SCR_ASSERT(rs_script_ascii_key('?', &sc, &sh) && sc == 0x35u && sh);
    SCR_ASSERT(rs_script_ascii_key('\n', &sc, &sh) && sc == 0x1cu);
    SCR_ASSERT(!rs_script_ascii_key(0x7fu, &sc, &sh) && !rs_script_ascii_key(0x80u, &sc, &sh) &&
               !rs_script_ascii_key('\r', &sc, &sh));
    return 0;
}

static int test_script_json(void) {
    proven_allocator_t a = proven_heap_allocator();
    proven_u8str_t s = { 0 };
    SCR_ASSERT(rs_script_json_escape(a, &s, PROVEN_LIT("a\"b\\c\n\x01\x7f\xed\x95\x9c")) == PROVEN_OK);
    proven_u8str_view_t v = proven_u8str_as_view(&s);
    const char *want = "a\\\"b\\\\c\\n\\u0001\\u007f\xed\x95\x9c";
    SCR_ASSERT(v.size == strlen(want) && memcmp(v.ptr, want, v.size) == 0);
    proven_u8str_destroy(a, &s);
    return 0;
}

static uint32_t scr_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Decodes what rs_png_encode_bgrx writes and compares it with the source region. */
static int scr_png_check(const uint8_t *px, uint32_t width, size_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                         proven_u8str_view_t png) {
    proven_allocator_t a = proven_heap_allocator();
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
    SCR_ASSERT(png.size > 8u + 25u + 12u + 12u && memcmp(png.ptr, sig, 8u) == 0);
    (void)width;
    size_t off = 8u;
    uint8_t *idat = nullptr;
    size_t idat_n = 0u;
    bool ihdr = false, iend = false;
    while (off + 12u <= png.size) {
        uint32_t len = scr_be32(png.ptr + off);
        SCR_ASSERT(off + 12u + len <= png.size);
        const uint8_t *type = png.ptr + off + 4u;
        SCR_ASSERT(proven_crc32((proven_mem_view_t){ .ptr = type, .size = 4u + len }) == scr_be32(type + 4u + len));
        if (memcmp(type, "IHDR", 4u) == 0) {
            SCR_ASSERT(len == 13u && scr_be32(type + 4u) == w && scr_be32(type + 8u) == h);
            SCR_ASSERT(type[12] == 8u && type[13] == 2u && type[14] == 0u && type[15] == 0u && type[16] == 0u);
            ihdr = true;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            SCR_ASSERT(idat == nullptr);
            idat = (uint8_t *)type + 4u;
            idat_n = len;
        } else if (memcmp(type, "IEND", 4u) == 0) {
            SCR_ASSERT(len == 0u && off + 12u == png.size);
            iend = true;
        }
        off += 12u + len;
    }
    SCR_ASSERT(ihdr && iend && idat != nullptr);
    size_t row = (size_t)w * 3u + 1u;
    uint8_t *raw = malloc(row * h);
    SCR_ASSERT(raw != nullptr);
    proven_size_t got = 0u;
    SCR_ASSERT(proven_inflate_all(a, PROVEN_DEFLATE_ZLIB, (proven_mem_view_t){ .ptr = idat, .size = idat_n },
                                  (proven_mem_mut_t){ .ptr = raw, .size = row * h }, &got, nullptr) == PROVEN_OK);
    SCR_ASSERT(got == row * h);
    int bad = 0;
    for (uint32_t j = 0u; j < h && !bad; ++j) {
        uint8_t *d = raw + j * row;
        if (d[0] != 1u) bad = 1;
        for (uint32_t i = 0u; i < (size_t)w * 3u; ++i) {
            if (i >= 3u) d[1u + i] = (uint8_t)(d[1u + i] + d[1u + i - 3u]);   /* undo Sub */
        }
        for (uint32_t i = 0u; i < w && !bad; ++i) {
            const uint8_t *s = px + (size_t)(y + j) * stride + (size_t)(x + i) * 4u;
            if (d[1u + i * 3u] != s[2] || d[2u + i * 3u] != s[1] || d[3u + i * 3u] != s[0]) bad = 1;
        }
    }
    free(raw);
    SCR_ASSERT(!bad);
    return 0;
}

static int test_png(void) {
    proven_allocator_t a = proven_heap_allocator();
    const uint32_t W = 97u, H = 61u;
    const size_t stride = (size_t)W * 4u + 12u;   /* padding after each row */
    uint8_t *px = malloc(stride * H);
    SCR_ASSERT(px != nullptr);
    uint32_t rng = 12345u;
    for (uint32_t j = 0u; j < H; ++j) {
        for (uint32_t i = 0u; i < W; ++i) {
            uint8_t *p = px + j * stride + i * 4u;
            rng = rng * 1103515245u + 12345u;
            if (j < 20u) { p[0] = (uint8_t)i; p[1] = (uint8_t)j; p[2] = (uint8_t)(i ^ j); }   /* gradients */
            else if (j < 40u) { p[0] = 10u; p[1] = 200u; p[2] = 30u; }                         /* flat */
            else { p[0] = (uint8_t)(rng >> 8); p[1] = (uint8_t)(rng >> 16); p[2] = (uint8_t)(rng >> 24); }   /* noise */
            p[3] = (uint8_t)(rng >> 3);   /* alpha is ignored */
        }
        memset(px + j * stride + W * 4u, 0xee, 12u);
    }
    proven_u8str_t png = { 0 };
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, 0u, 0u, W, H, &png) == PROVEN_OK);
    SCR_ASSERT(scr_png_check(px, W, stride, 0u, 0u, W, H, proven_u8str_as_view(&png)) == 0);
    proven_u8str_destroy(a, &png);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, 13u, 17u, 40u, 30u, &png) == PROVEN_OK);
    SCR_ASSERT(scr_png_check(px, W, stride, 13u, 17u, 40u, 30u, proven_u8str_as_view(&png)) == 0);
    proven_u8str_destroy(a, &png);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, W - 1u, H - 1u, 1u, 1u, &png) == PROVEN_OK);
    SCR_ASSERT(scr_png_check(px, W, stride, W - 1u, H - 1u, 1u, 1u, proven_u8str_as_view(&png)) == 0);
    proven_u8str_destroy(a, &png);
    /* Regions outside the image, empty regions and a short stride are refused. */
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, W - 1u, 0u, 2u, 1u, &png) == PROVEN_ERR_INVALID_ARG);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, 0u, H, 1u, 1u, &png) == PROVEN_ERR_INVALID_ARG);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, 0u, 0u, 0u, 1u, &png) == PROVEN_ERR_INVALID_ARG);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, W * 4u - 1u, 0u, 0u, 1u, 1u, &png) == PROVEN_ERR_INVALID_ARG);
    SCR_ASSERT(rs_png_encode_bgrx(a, px, W, H, stride, 0xffffffffu, 0u, 2u, 1u, &png) == PROVEN_ERR_INVALID_ARG);
    free(px);
    return 0;
}

/* Random bytes: every line parses or is refused with a line-numbered message, never more. */
static int test_script_fuzz(void) {
    static const char *const words[] = {
        "connect", "key", "type", "click", "drag", "shot", "wait-still", "wait-pixel", "sleep", "wheel",
        "\"", "\\", "#", "timeout=", "tol=", "ca=", "+", "ctrl", "1", "-5", "65535", "#ff00ff", "1.5s", " ", "\t",
    };
    char line[200];
    uint32_t rng = 777u;
    for (int it = 0; it < 20000; ++it) {
        size_t n = 0u;
        rng = rng * 1664525u + 1013904223u;
        int parts = 1 + (int)((rng >> 8) % 9u);
        for (int p = 0; p < parts; ++p) {
            rng = rng * 1664525u + 1013904223u;
            const char *w = words[(rng >> 8) % (sizeof(words) / sizeof(words[0]))];
            size_t wl = strlen(w);
            if (n + wl + 2u >= sizeof(line)) break;
            memcpy(line + n, w, wl);
            n += wl;
            if ((rng >> 20) & 1u) line[n++] = ' ';
            if (((rng >> 21) & 7u) == 0u) line[n++] = (char)(rng >> 24);
        }
        proven_err_t e = rs_script_parse_line((proven_u8str_view_t){ .ptr = (const uint8_t *)line, .size = n }, 7u,
                                              &g_cmd, g_err, sizeof(g_err));
        SCR_ASSERT(e == PROVEN_OK || (e == PROVEN_ERR_INVALID_FORMAT && strncmp(g_err, "line 7: ", 8u) == 0));
        SCR_ASSERT(memchr(g_cmd.text, '\0', sizeof(g_cmd.text)) != nullptr && g_cmd.nkeys <= RS_SCRIPT_KEYS_MAX);
    }
    return 0;
}

/* The screen checks behind shot, wait-change, wait-still and wait-pixel. */
static int test_script_screen(void) {
    enum { W = 8, H = 6 };
    static uint8_t px[H][W * 4];
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            px[y][x * 4 + 0] = (uint8_t)(x * 10);        /* B */
            px[y][x * 4 + 1] = (uint8_t)(y * 20);        /* G */
            px[y][x * 4 + 2] = (uint8_t)(100 + x + y);   /* R */
            px[y][x * 4 + 3] = 0xffu;
        }
    }
    uint32_t x = 9u, y = 9u, w = 9u, h = 9u;
    SCR_ASSERT(scr_ok("wait-change", RS_CMD_WAIT_CHANGE));
    SCR_ASSERT(rs_script_region(&g_cmd, W, H, &x, &y, &w, &h) && x == 0u && y == 0u && w == W && h == H);
    SCR_ASSERT(!rs_script_region(&g_cmd, 0u, H, &x, &y, &w, &h));
    SCR_ASSERT(scr_ok("shot a.png 2 1 6 5", RS_CMD_SHOT));
    SCR_ASSERT(rs_script_region(&g_cmd, W, H, &x, &y, &w, &h) && x == 2u && y == 1u && w == 6u && h == 5u);
    SCR_ASSERT(scr_ok("shot a.png 2 1 7 5", RS_CMD_SHOT));     /* one column past the right edge */
    SCR_ASSERT(!rs_script_region(&g_cmd, W, H, &x, &y, &w, &h));
    SCR_ASSERT(scr_ok("shot a.png 0 2 8 5", RS_CMD_SHOT));     /* one row past the bottom */
    SCR_ASSERT(!rs_script_region(&g_cmd, W, H, &x, &y, &w, &h));
    SCR_ASSERT(scr_ok("wait-still 5 5 9999 9999 1s", RS_CMD_WAIT_STILL));
    SCR_ASSERT(!rs_script_region(&g_cmd, W, H, &x, &y, &w, &h));

    uint64_t whole = rs_script_region_hash(&px[0][0], W * 4u, 0u, 0u, W, H);
    uint64_t part = rs_script_region_hash(&px[0][0], W * 4u, 2u, 1u, 3u, 2u);
    px[0][3] = 0x00u;                                           /* the fourth byte does not count */
    SCR_ASSERT(rs_script_region_hash(&px[0][0], W * 4u, 0u, 0u, W, H) == whole);
    px[4][7 * 4 + 1] ^= 1u;                                     /* one bit outside the part */
    uint64_t whole2 = rs_script_region_hash(&px[0][0], W * 4u, 0u, 0u, W, H);
    SCR_ASSERT(whole2 != whole);
    SCR_ASSERT(rs_script_region_hash(&px[0][0], W * 4u, 2u, 1u, 3u, 2u) == part);
    px[2][4 * 4 + 2] ^= 0x80u;                                  /* one bit inside the part */
    SCR_ASSERT(rs_script_region_hash(&px[0][0], W * 4u, 2u, 1u, 3u, 2u) != part);
    px[2][4 * 4 + 2] ^= 0x80u;
    px[4][7 * 4 + 1] ^= 1u;
    SCR_ASSERT(rs_script_region_hash(&px[0][0], W * 4u, 0u, 0u, W, H) == whole);

    const uint8_t pix[4] = { 0x30, 0x20, 0x10, 0x00 };        /* rgb #102030 */
    SCR_ASSERT(rs_script_pixel_match(pix, 0x102030u, 0u));
    SCR_ASSERT(!rs_script_pixel_match(pix, 0x302010u, 0u));    /* channel order */
    SCR_ASSERT(!rs_script_pixel_match(pix, 0x102031u, 0u));
    SCR_ASSERT(rs_script_pixel_match(pix, 0x102031u, 1u));
    SCR_ASSERT(rs_script_pixel_match(pix, 0x0d1d2du, 3u) && !rs_script_pixel_match(pix, 0x0c1d2du, 3u));
    SCR_ASSERT(rs_script_pixel_match(pix, 0xffffffu, 255u));
    return 0;
}

int test_script_run_all(void) {
    if (test_script_parse() != 0) return 1;
    if (test_script_vm_commands() != 0) return 1;
    if (test_script_keys() != 0) return 1;
    if (test_script_json() != 0) return 1;
    if (test_png() != 0) return 1;
    if (test_script_fuzz() != 0) return 1;
    if (test_script_screen() != 0) return 1;
    printf("rubraspice test_script: script parser, key names, JSON, PNG writer, 20000-line fuzz and screen checks passed\n");
    return 0;
}
