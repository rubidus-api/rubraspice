/* SPDX-License-Identifier: MIT */
/* The JSON reader and the MCP side of rubraspice-cli (R6.9, T067). */
#include "test_mcp.h"

#include "rs_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MC_ASSERT(expr)                                                       \
    do {                                                                      \
        if (!(expr)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);   \
            return 1;                                                         \
        }                                                                     \
    } while (0)

static proven_err_t mc_json(const char *s, rs_json_doc_t *d) {
    return rs_json_parse(proven_heap_allocator(), proven_u8str_view_from_cstr(s), d);
}

static int test_json(void) {
    static const char *const good[] = {
        "0", "-0", "1.5e-3", "\"\"", "null", "true", "[]", "{}", " [ 1 , 2 ] ", "{\"a\":{\"b\":[1,{}]}}", "\"\\u0000\"", "\"\\ud83d\\ude00\"", "1E+2",
    };
    static const char *const bad[] = {
        "", " ", "01", "-", "+1", ".5", "1.", "1e", "tru", "nul", "\"", "\"\\x\"", "\"\\u12g4\"", "\"\\ud83d\"", "\"\\ude00\"", "\"\\ud83d\\u0041\"",
        "\"a\nb\"", "\"\\", "\"\\u12", "[1,]", "[,1]", "[1 2]", "[", "]", "{\"a\"}", "{\"a\":}", "{a:1}", "{\"a\":1,}", "{1:2}", "1 2", "{} x", "'a'",
        "\"\xff\"", "\"\xc0\x80\"", "NaN", "[1}", "\xef\xbb\xbf{}",
    };
    rs_json_doc_t d;
    for (size_t i = 0u; i < sizeof(good) / sizeof(good[0]); ++i) {
        if (mc_json(good[i], &d) != PROVEN_OK) fprintf(stderr, "good: %s\n", good[i]);
        MC_ASSERT(d.nodes != nullptr);
        rs_json_free(&d);
    }
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        proven_err_t e = mc_json(bad[i], &d);
        if (e != PROVEN_ERR_INVALID_FORMAT) fprintf(stderr, "bad: %s\n", bad[i]);
        MC_ASSERT(e == PROVEN_ERR_INVALID_FORMAT && d.nodes == nullptr);
    }
    char b[64];
    int64_t v = 0;
    MC_ASSERT(mc_json("{\"a\\/b\":\"\\ud55c\\n\\ud83d\\ude00\",\"n\":[7,-3.00,2.5,1e2,99999999999999999999],\"z\":\"\\u0000\",\"d\":1,\"d\":2,\"t\":true}", &d) == PROVEN_OK);
    MC_ASSERT(rs_json_text(&d, rs_json_get(&d, 0u, "a/b"), b, sizeof(b)) && strcmp(b, "한\n😀") == 0);
    MC_ASSERT(!rs_json_text(&d, rs_json_get(&d, 0u, "a/b"), b, 8u) && rs_json_text(&d, rs_json_get(&d, 0u, "a/b"), b, 9u));
    MC_ASSERT(!rs_json_text(&d, rs_json_get(&d, 0u, "z"), b, sizeof(b)));      /* a NUL would cut it */
    MC_ASSERT(rs_json_get(&d, 0u, "d") == RS_JSON_NONE && rs_json_get(&d, 0u, "a") == RS_JSON_NONE);
    MC_ASSERT(rs_json_true(&d, rs_json_get(&d, 0u, "t")));
    uint32_t n = rs_json_get(&d, 0u, "n"), e = rs_json_first(&d, n);
    MC_ASSERT(rs_json_int(&d, e, 0, 9, &v) && v == 7 && !rs_json_int(&d, e, 0, 6, &v));
    e = rs_json_after(&d, n, e);
    MC_ASSERT(rs_json_int(&d, e, -5, 5, &v) && v == -3);
    for (int i = 0; i < 3; ++i) { e = rs_json_after(&d, n, e); MC_ASSERT(e != RS_JSON_NONE && !rs_json_int(&d, e, INT64_MIN, INT64_MAX, &v)); }
    MC_ASSERT(rs_json_after(&d, n, e) == RS_JSON_NONE);
    rs_json_free(&d);

    /* the limits: depth, nodes, bytes */
    char *big = malloc(RS_JSON_MAX_BYTES + 2u);
    MC_ASSERT(big != nullptr);
    for (uint32_t depth = RS_JSON_MAX_DEPTH; depth <= RS_JSON_MAX_DEPTH + 1u; ++depth) {
        memset(big, '[', depth);
        memset(big + depth, ']', depth);
        big[2u * depth] = '\0';
        MC_ASSERT(mc_json(big, &d) == (depth == RS_JSON_MAX_DEPTH ? PROVEN_OK : PROVEN_ERR_OUT_OF_BOUNDS));
        rs_json_free(&d);
    }
    size_t o = 0u;
    big[o++] = '[';
    for (uint32_t i = 0u; i < RS_JSON_MAX_NODES; ++i) { big[o++] = '1'; big[o++] = ','; }
    big[o - 1u] = ']';
    big[o] = '\0';
    MC_ASSERT(mc_json(big, &d) == PROVEN_ERR_OUT_OF_BOUNDS);
    memset(big, ' ', RS_JSON_MAX_BYTES + 1u);
    big[0] = '1';
    big[RS_JSON_MAX_BYTES + 1u] = '\0';
    MC_ASSERT(mc_json(big, &d) == PROVEN_ERR_OUT_OF_BOUNDS);
    free(big);
    return 0;
}

#ifndef _WIN32
#include "rs_cli_mcp.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    int             calls;
    size_t          n;
    rs_script_cmd_t c[4];
    bool            fail;
    const char     *peek;     /* comes in while the call runs */
    rs_mcp_t       *m;
    const char     *say;
} mc_host_t;

static bool mc_run(void *ctx, const rs_script_cmd_t *cmds, size_t n, proven_u8str_t *out, proven_u8str_t *png) {
    mc_host_t *h = ctx;
    proven_allocator_t a = proven_heap_allocator();
    ++h->calls;
    h->n = n;
    for (size_t i = 0u; i < n && i < 4u; ++i) h->c[i] = cmds[i];
    if (h->peek != nullptr) rs_mcp_peek(h->m, proven_u8str_view_from_cstr(h->peek));
    if (!proven_is_ok(proven_u8str_append_grow(a, out, proven_u8str_view_from_cstr(h->say != nullptr ? h->say : "{\"ok\":true}\n")))) return false;
    if (cmds[0].kind == RS_CMD_SHOT && cmds[0].text[0] == '\0') {
        proven_result_u8str_t r = proven_u8str_create_from_view(a, PROVEN_LIT("\x89PNG!"));
        *png = r.value;
    }
    return !h->fail;
}

static char g_ans[65536];

/* The answer without its line end; "" when there is none. Checks that it is one line of JSON. */
static const char *mc_ask(rs_mcp_t *m, const char *line) {
    proven_u8str_t out = { 0 };
    bool sent = rs_mcp_handle(m, proven_u8str_view_from_cstr(line), &out);
    proven_u8str_view_t v = proven_u8str_as_view(&out);
    g_ans[0] = '\0';
    if (sent) {
        rs_json_doc_t d;
        if (v.size == 0u || v.size >= sizeof(g_ans) || v.ptr[v.size - 1u] != '\n' || memchr(v.ptr, '\n', v.size - 1u) != nullptr ||
            !proven_is_ok(rs_json_parse(proven_heap_allocator(), v, &d))) {
            snprintf(g_ans, sizeof(g_ans), "NOT ONE LINE OF JSON");
        } else {
            memcpy(g_ans, v.ptr, v.size - 1u);
            g_ans[v.size - 1u] = '\0';
            rs_json_free(&d);
        }
    }
    if (v.ptr != nullptr) proven_u8str_destroy(proven_heap_allocator(), &out);
    return g_ans;
}

#define META "\"_meta\":{\"io.modelcontextprotocol/protocolVersion\":\"2026-07-28\",\"io.modelcontextprotocol/clientCapabilities\":{}}"

static const char *mc_call(rs_mcp_t *m, const char *name, const char *args) {
    static char line[8192];
    snprintf(line, sizeof(line), "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s," META "}}", name, args);
    return mc_ask(m, line);
}

static bool mc_has(const char *s, const char *part) {
    if (strstr(s, part) != nullptr) return true;
    fprintf(stderr, "  not in the answer: %s\n  %.400s\n", part, s);
    return false;
}

static int test_mcp_protocol(void) {
    mc_host_t h = { 0 };
    rs_mcp_t m = { .alloc = proven_heap_allocator(), .host = { .ctx = &h, .run = mc_run } };
    h.m = &m;
    /* the stateless revision */
    const char *a = mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":\"d\\u0041\",\"method\":\"server/discover\",\"params\":{" META "}}");
    MC_ASSERT(mc_has(a, "\"id\":\"d\\u0041\"") && mc_has(a, "\"supportedVersions\":[\"2026-07-28\"]") && mc_has(a, "\"resultType\":\"complete\"") &&
              mc_has(a, "\"tools\":{}") && mc_has(a, "serverInfo") && mc_has(a, "\"ttlMs\"") && mc_has(a, "\"instructions\""));
    a = mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{" META "}}");
    MC_ASSERT(mc_has(a, "\"resultType\":\"complete\"") && mc_has(a, "\"cacheScope\":\"public\""));
    rs_json_doc_t d;
    MC_ASSERT(mc_json(a, &d) == PROVEN_OK);
    uint32_t tools = rs_json_get(&d, rs_json_get(&d, 0u, "result"), "tools"), count = 0u;
    for (uint32_t t = rs_json_first(&d, tools); t != RS_JSON_NONE; t = rs_json_after(&d, tools, t)) {
        ++count;
        MC_ASSERT(rs_json_str_is(&d, rs_json_get(&d, rs_json_get(&d, t, "inputSchema"), "type"), "object"));
        MC_ASSERT(rs_json_is(&d, rs_json_get(&d, t, "annotations"), RS_JSON_OBJECT) && rs_json_is(&d, rs_json_get(&d, t, "description"), RS_JSON_STRING));
    }
    rs_json_free(&d);
    MC_ASSERT(count == 9u);
    a = mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{\"_meta\":{\"io.modelcontextprotocol/protocolVersion\":\"1900-01-01\",\"io.modelcontextprotocol/clientCapabilities\":{}}}}");
    MC_ASSERT(mc_has(a, "-32022") && mc_has(a, "\"supported\":[\"2026-07-28\"]") && mc_has(a, "\"requested\":\"1900-01-01\""));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{\"_meta\":{\"io.modelcontextprotocol/protocolVersion\":\"2026-07-28\"}}}"), "-32602"));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}"), "-32602"));   /* neither kind */
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"resources/list\",\"params\":{" META "}}"), "-32601"));

    /* malformed messages, notifications, answers */
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":"), "-32700") && strstr(g_ans, "\"id\"") == nullptr);
    MC_ASSERT(mc_has(mc_ask(&m, "[]"), "-32600") && mc_has(mc_ask(&m, "{\"id\":1,\"method\":\"ping\"}"), "-32600"));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}"), "-32600"));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1.5,\"method\":\"ping\"}"), "-32600"));
    MC_ASSERT(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}")[0] == '\0');
    MC_ASSERT(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"method\":\"tools/call\",\"params\":{\"name\":\"key\",\"arguments\":{\"keys\":\"a\"}}}")[0] == '\0' && h.calls == 0);
    MC_ASSERT(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}")[0] == '\0');

    /* a cancelled call gets no answer; the cancellation of another one changes nothing */
    h.peek = "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":5}}";
    MC_ASSERT(mc_call(&m, "status", "{}")[0] == '\0' && h.calls == 1);
    h.peek = "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":\"5\"}}";
    MC_ASSERT(mc_has(mc_call(&m, "status", "{}"), "\"isError\":false"));
    h.peek = nullptr;

    /* the revisions with a handshake */
    a = mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},\"clientInfo\":{\"name\":\"t\",\"version\":\"1\"}}}");
    MC_ASSERT(mc_has(a, "\"id\":0") && mc_has(a, "\"protocolVersion\":\"2025-06-18\"") && strstr(a, "resultType") == nullptr);
    a = mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}");
    MC_ASSERT(mc_has(a, "\"tools\":[") && strstr(a, "ttlMs") == nullptr && strstr(a, "resultType") == nullptr);
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}"), "\"result\":{}"));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"server/discover\"}"), "-32601"));
    MC_ASSERT(mc_has(mc_ask(&m, "{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2031-01-01\"}}"), "\"protocolVersion\":\"2025-11-25\""));
    return 0;
}

static int test_mcp_tools(void) {
    static mc_host_t h;
    static rs_mcp_t m;
    m = (rs_mcp_t){ .alloc = proven_heap_allocator(), .host = { .ctx = &h, .run = mc_run } };
    h = (mc_host_t){ .m = &m };
    const char *a = mc_call(&m, "screen", "{}");
    MC_ASSERT(mc_has(a, "{\"type\":\"image\",\"mimeType\":\"image/png\",\"data\":\"iVBORyE=\"},{\"type\":\"text\",\"text\":\"{\\\"ok\\\":true}\"}") && h.n == 1u && !h.c[0].has_rect);
    (void)mc_call(&m, "screen", "{\"x\":1,\"y\":2,\"width\":30,\"height\":40.0}");
    MC_ASSERT(h.calls == 2 && h.c[0].kind == RS_CMD_SHOT && h.c[0].has_rect && h.c[0].x == 1 && h.c[0].y == 2 && h.c[0].w == 30 && h.c[0].h == 40);
    (void)mc_call(&m, "wait", "{\"still_ms\":700,\"timeout_ms\":60000}");
    MC_ASSERT(h.calls == 3 && h.c[0].kind == RS_CMD_WAIT_STILL && h.c[0].ms == 700u && h.c[0].timeout_ms == 60000u);
    (void)mc_call(&m, "click", "{\"x\":5,\"y\":6}");
    MC_ASSERT(h.calls == 4 && h.c[0].kind == RS_CMD_CLICK && h.c[0].button == RS_BTN_LEFT && h.c[0].x == 5 && h.c[0].y == 6);
    (void)mc_call(&m, "click", "{\"x\":5,\"y\":6,\"button\":\"right\",\"double\":true}");
    MC_ASSERT(h.calls == 5 && h.c[0].kind == RS_CMD_DOUBLE_CLICK && h.c[0].button == RS_BTN_RIGHT);
    (void)mc_call(&m, "key", "{\"keys\":\"ctrl+alt+del\"}");
    MC_ASSERT(h.calls == 6 && h.c[0].kind == RS_CMD_KEY && h.c[0].nkeys == 3u);
    (void)mc_call(&m, "type", "{\"text\":\"a\\\"b\\\\n # c\\n\"}");
    MC_ASSERT(h.calls == 7 && h.c[0].kind == RS_CMD_TYPE && strcmp(h.c[0].text, "a\"b\\n # c\n") == 0);
    (void)mc_call(&m, "type", "{\"text\":\"한글\",\"paste\":true}");
    MC_ASSERT(h.calls == 8 && h.n == 3u && h.c[0].kind == RS_CMD_CLIP_SET && strcmp(h.c[0].text, "한글") == 0 && h.c[1].kind == RS_CMD_KEY && h.c[2].kind == RS_CMD_SLEEP);
    (void)mc_call(&m, "clipboard", "{\"timeout_ms\":200}");
    MC_ASSERT(h.calls == 9 && h.c[0].kind == RS_CMD_CLIP_GET && h.c[0].timeout_ms == 200u);
    (void)mc_call(&m, "disconnect", "{}");
    MC_ASSERT(h.calls == 10 && h.c[0].kind == RS_CMD_DISCONNECT);
    (void)mc_call(&m, "run", "{\"commands\":[\"# note\",\"drag 1 2 3 4\",\"wheel -3\",\"clip-set \\\"x\\\"\"]}");
    MC_ASSERT(h.calls == 11 && h.n == 3u && h.c[0].kind == RS_CMD_DRAG && h.c[1].wheel == -3 && h.c[2].line == 4u);
    h.fail = true;
    MC_ASSERT(mc_has(mc_call(&m, "status", "{}"), "\"isError\":true"));
    h.fail = false;
    h.say = "bad \xff text";   /* never invalid UTF-8 on the wire */
    MC_ASSERT(mc_has(mc_call(&m, "status", "{}"), "not valid UTF-8") && mc_has(g_ans, "\"isError\":true"));
    h.say = nullptr;

    /* told as a result the model can read, and nothing runs */
    static const char *const wrong[][3] = {
        { "screen", "{\"x\":1}", "a region needs" }, { "screen", "{\"with\":1}", "unknown argument" }, { "screen", "{\"x\":0,\"y\":0,\"width\":0,\"height\":5}", "width must be" },
        { "click", "{\"x\":1}", "y must be" }, { "click", "{\"x\":\"1\",\"y\":2}", "x must be" }, { "click", "{\"x\":1,\"y\":2,\"button\":\"up\"}", "button must be" },
        { "click", "{\"x\":1,\"x\":1,\"y\":2}", "twice" }, { "click", "{\"x\":1,\"y\":2,\"double\":1}", "true or false" },
        { "key", "{\"keys\":\"a # b\"}", "one key" }, { "key", "{\"keys\":\"nosuch\"}", "unknown key" }, { "key", "{}", "one key" },
        { "type", "{\"text\":\"한글\"}", "paste: true" }, { "type", "{\"text\":\"\"}", "1 to 1000" }, { "type", "{\"text\":\"a\\u0000b\"}", "1 to 1000" },
        { "wait", "{\"timeout_ms\":60001}", "timeout_ms must be" }, { "status", "{\"a\":1}", "takes: nothing" },
        { "run", "{}", "at least one" }, { "run", "{\"commands\":[]}", "at least one" }, { "run", "{\"commands\":\"key a\"}", "at least one" },
        { "run", "{\"commands\":[\"key a\",\"bogus\"]}", "line 2: unknown command" }, { "run", "{\"commands\":[\"key a\\nkey b\"]}", "command 1" },
        { "run", "{\"commands\":[\"key a\",\"connect 10.0.0.1 5900 plain\"]}", "the user chose the server" }, { "run", "{\"commands\":[\"connect other\"]}", "the user chose the server" },
        { "run", "{\"commands\":[\"sleep 61s\"]}", "60 s" }, { "run", "{\"commands\":[\"wait-change timeout=2m\"]}", "60 s" },
        { "run", "{\"commands\":[\"shot a.png\"]}", "--files" }, { "run", "{\"commands\":[\"upload a\"]}", "--files" },
        { "run", "{\"commands\":[\"audio-wav a.wav 1s\"]}", "--files" }, { "run", "{\"commands\":[\"record-start a.mp4\"]}", "--files" },
    };
    int before = h.calls;
    for (size_t i = 0u; i < sizeof(wrong) / sizeof(wrong[0]); ++i) {
        a = mc_call(&m, wrong[i][0], wrong[i][1]);
        MC_ASSERT(mc_has(a, wrong[i][2]) && mc_has(a, "\"isError\":true"));
    }
    MC_ASSERT(mc_has(mc_call(&m, "nosuch", "{}"), "-32602") && mc_has(mc_call(&m, "status", "[]"), "-32602"));
    MC_ASSERT(h.calls == before);

    m.host.files_dir = "/data/out";
    (void)mc_call(&m, "run", "{\"commands\":[\"shot sub/a.png\",\"upload b.txt\"]}");
    MC_ASSERT(h.calls == before + 1 && strcmp(h.c[0].text, "/data/out/sub/a.png") == 0 && strcmp(h.c[1].text, "/data/out/b.txt") == 0);
    static const char *const out[] = { "../a", "/etc/passwd", "a/../../b", "a//b", "a/", "..", ".", ".ssh/id", "c:a", "C:\\a", "a\\b", "\\\\h\\s", "a:b", "nul?", "" };
    char p[64];
    for (size_t i = 0u; i < sizeof(out) / sizeof(out[0]); ++i) {
        if (rs_mcp_path("d", out[i], p, sizeof(p))) fprintf(stderr, "path: %s\n", out[i]);
        MC_ASSERT(!rs_mcp_path("d", out[i], p, sizeof(p)));
    }
    MC_ASSERT(mc_has(mc_call(&m, "run", "{\"commands\":[\"upload ../x\"]}"), "inside the folder") && h.calls == before + 1);
    MC_ASSERT(rs_mcp_path("d", "보고서 1.png", p, sizeof(p)) && strcmp(p, "d/보고서 1.png") == 0 && !rs_mcp_path("d", "a.png", p, 7u));
    return 0;
}

/* Broken copies of real messages: an answer is always one line of JSON, and nothing crashes. */
static int test_mcp_fuzz(void) {
    static const char *const seeds[] = {
        "{\"jsonrpc\":\"2.0\",\"id\":\"a\\u0041\",\"method\":\"tools/call\",\"params\":{\"name\":\"type\",\"arguments\":{\"text\":\"\\ud83d\\ude00\\n\",\"paste\":true}," META "}}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"run\",\"arguments\":{\"commands\":[\"drag 1 2 3 4\",\"shot a/b.png 1 2 3 4\"]}," META "}}",
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"click\",\"arguments\":{\"x\":10,\"y\":20.0,\"button\":\"left\"}," META "}}",
    };
    static mc_host_t h;
    static rs_mcp_t m;
    m = (rs_mcp_t){ .alloc = proven_heap_allocator(), .host = { .ctx = &h, .run = mc_run, .files_dir = "d" } };
    h = (mc_host_t){ .m = &m };
    static const char marks[] = "{}[]\",:\\u0-e.1 \x01\x80\xff";
    uint32_t x = 2463534242u;
    int ran = 0;
    for (int i = 0; i < 40000; ++i) {
        char s[600];
        snprintf(s, sizeof(s), "%s", seeds[i % 4]);
        size_t n = strlen(s);
        for (int k = i % 5; k > 0; --k) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            size_t at = x % n;
            if ((x >> 16) % 4u == 0u) { memmove(s + at, s + at + 1u, n - at); --n; }
            else s[at] = marks[(x >> 20) % (sizeof(marks) - 1u)];
        }
        if ((x >> 8) % 16u == 0u && i % 5 != 0) s[x % n] = '\0';
        rs_mcp_peek(&m, proven_u8str_view_from_cstr(s));
        int before = h.calls;
        MC_ASSERT(strcmp(mc_ask(&m, s), "NOT ONE LINE OF JSON") != 0);
        ran += h.calls - before;
        if (i % 5 == 0) MC_ASSERT(g_ans[0] != '\0');
        if (h.calls > before && h.c[0].kind == RS_CMD_SHOT) MC_ASSERT(h.c[0].text[0] == '\0' || strncmp(h.c[0].text, "d/", 2u) == 0);
    }
    MC_ASSERT(ran > 6000);
    return 0;
}

/* The program itself: what it writes, a server that is not there, a line too long, and the end of its input. */
static int test_mcp_program(const char *exe) {
    if (access(exe, X_OK) != 0) { fprintf(stderr, "test_mcp: %s is missing\n", exe); return 1; }
    char dir[] = "/tmp/rubraspice_mcp_XXXXXX", in[64], cmd[1024];
    MC_ASSERT(mkdtemp(dir) != nullptr);
    snprintf(in, sizeof(in), "%s/in", dir);
    FILE *f = fopen(in, "w");
    MC_ASSERT(f != nullptr);
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"server/discover\",\"params\":{" META "}}\r\n\n");
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"status\"," META "}}\n");
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"screen\"," META "}}\n");
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"disconnect\"," META "}}\n");
    for (int i = 0; i < 700000; ++i) fputc('x', f);
    fprintf(f, "\n{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"key\",\"arguments\":{\"keys\":\"a\"}," META "}}\n");
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":5}}\n");
    fprintf(f, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"ping\"}\n{\"jsonrpc\":\"2.0\",\"id\":7");
    fclose(f);
    snprintf(cmd, sizeof(cmd), "RT_PW=secret-pw-xyz timeout 60 %s --mcp --connect '127.0.0.1 1 plain' --password-env RT_PW < %s 2>%s/err", exe, in, dir);
    FILE *p = popen(cmd, "r");
    MC_ASSERT(p != nullptr);
    static char all[131072];
    size_t n = fread(all, 1u, sizeof(all) - 1u, p);
    all[n] = '\0';
    int st = pclose(p);
    snprintf(cmd, sizeof(cmd), "grep -q secret-pw %s/err", dir);
    bool leaked = system(cmd) == 0;
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
    MC_ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !leaked && strstr(all, "secret-pw") == nullptr);
    char *line[8] = { nullptr };
    size_t k = 0u;
    for (char *s = strtok(all, "\n"); s != nullptr && k < 8u; s = strtok(nullptr, "\n")) line[k++] = s;
    if (k != 6u) fprintf(stderr, "test_mcp: %zu answers\n", k);
    MC_ASSERT(k == 6u);
    MC_ASSERT(mc_has(line[0], "\"id\":1,") && mc_has(line[1], "\\\"connected\\\":false") && mc_has(line[2], "connection refused") && mc_has(line[2], "\"isError\":true"));
    MC_ASSERT(mc_has(line[3], "\"id\":4,") && mc_has(line[3], "\"isError\":false") && mc_has(line[4], "too large"));
    MC_ASSERT(mc_has(line[5], "\"id\":6,"));   /* 5 was cancelled before it began */

    static const char *const usage[] = {
        "--mcp --password-env RT_PW", "--mcp --connect p", "--mcp --connect 'a b c d e' --password-env RT_PW", "--mcp --connect p --password-fd 0",
        "--mcp --connect p --password-env RT_PW --files /nonexistent", "--mcp --connect p --password-env RT_PW --stdin", "--connect p --password-env RT_PW --stdin",
        "--mcp --connect p --password-env RT_PW --dry-run",
    };
    for (size_t i = 0u; i < sizeof(usage) / sizeof(usage[0]); ++i) {
        snprintf(cmd, sizeof(cmd), "RT_PW=x timeout 20 %s %s </dev/null >/dev/null 2>&1", exe, usage[i]);
        st = system(cmd);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 2) fprintf(stderr, "usage: %s\n", usage[i]);
        MC_ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 2);
    }
    return 0;
}
#endif

int test_mcp_run_all(void) {
    if (test_json() != 0) return 1;
#ifndef _WIN32
    if (test_mcp_protocol() != 0) return 1;
    if (test_mcp_tools() != 0) return 1;
    if (test_mcp_fuzz() != 0) return 1;
    char exe[512];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 32u);   /* the runner built beside this test */
    MC_ASSERT(n > 0);
    exe[n] = '\0';
    char *slash = strrchr(exe, '/');
    MC_ASSERT(slash != nullptr);
    memcpy(slash, "/rubraspice-cli", 16u);
    if (test_mcp_program(exe) != 0) return 1;
#endif
    printf("rubraspice test_mcp: JSON reader, both kinds of MCP revision, tools and what they refuse, 40000 broken messages, the program itself passed\n");
    return 0;
}
