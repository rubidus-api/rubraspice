/* SPDX-License-Identifier: MIT */
/* Screen recording (R6.7, T054). The time is given to the recorder, so the expected length and the
 * place of the sound are exact. The file is read back with the ffmpeg program: a screen that turns
 * white and a tone that begins at the same moment must be at that moment in the file, both. */
#include "test_rec.h"

#include "rs_rec.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RT_ASSERT(expr)                                                       \
    do {                                                                      \
        if (!(expr)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            return 1;                                                         \
        }                                                                     \
    } while (0)

static bool rt_near(uint8_t a, int b) { return a >= b - 1 && a <= b + 1; }

static int test_rec_logic(void) {
    RT_ASSERT(rs_rec_due(10u, 0u, 0u) == 1u && rs_rec_due(10u, 99u, 1u) == 0u && rs_rec_due(10u, 100u, 1u) == 1u);
    RT_ASSERT(rs_rec_due(10u, 1000u, 1u) == 10u && rs_rec_due(30u, 3600000u, 0u) == 108001u);

    RT_ASSERT(rs_rec_nv12_size(16u, 16u) == 384u && rs_rec_nv12_size(17u, 16u) == 0u && rs_rec_nv12_size(14u, 16u) == 0u);
    /* white, black, red, blue as BT.709 limited range (ITU-R BT.709-6, 3.4) */
    static const struct { uint8_t bgr[3]; int y, u, v; } k[] = {
        { { 255, 255, 255 }, 235, 128, 128 }, { { 0, 0, 0 }, 16, 128, 128 },
        { { 0, 0, 255 }, 63, 102, 240 }, { { 255, 0, 0 }, 32, 240, 118 },
    };
    static uint8_t img[20 * 18 * 4], out[384];
    for (size_t c = 0u; c < sizeof(k) / sizeof(k[0]); ++c) {
        memset(img, 0x55, sizeof(img));   /* outside the region: must not show */
        for (size_t y = 1u; y < 17u; ++y) {
            for (size_t x = 3u; x < 19u; ++x) memcpy(img + (y * 20u + x) * 4u, k[c].bgr, 3u);
        }
        rs_rec_nv12(img, 80u, 3u, 1u, 16u, 16u, out);
        for (size_t i = 0u; i < 256u; ++i) RT_ASSERT(rt_near(out[i], k[c].y));
        for (size_t i = 256u; i < 384u; i += 2u) RT_ASSERT(rt_near(out[i], k[c].u) && rt_near(out[i + 1u], k[c].v));
    }

    rs_rec_sound_t s = { .rate = 48000u };
    RT_ASSERT(rs_rec_sound_pad(&s, 12000u) == 0u && rs_rec_sound_pad(&s, 24000u) == 12000u);
    RT_ASSERT(rs_rec_sound_gap(&s, 24000u) == 12000u && s.written == 24000u);
    RT_ASSERT(rs_rec_sound_gap(&s, 30000u) == 0u);   /* running: packets follow each other */
    s.running = false;
    RT_ASSERT(rs_rec_sound_gap(&s, 20000u) == 0u);   /* never backwards */
    RT_ASSERT(!rs_rec_sound_ahead(&s, 0u) && (s.written = 24001u, rs_rec_sound_ahead(&s, 0u)));

    /* 441 mono frames of a ramp at 44.1 kHz: 480 stereo ones, still a ramp */
    uint8_t in[882], res[482 * 4];
    for (size_t i = 0u; i < 441u; ++i) rs_put_u16_le(in + i * 2u, (uint16_t)(i * 48u));
    s = (rs_rec_sound_t){ .rate = 48000u };
    RT_ASSERT(rs_rec_sound_cap(&s, 441u, 44100u) == 482u);
    size_t n = rs_rec_sound_convert(&s, in, 441u, 1u, 44100u, res);
    RT_ASSERT(n >= 479u && n <= 481u && s.written == n);
    for (size_t i = 2u; i < n; ++i) {
        int v = (int16_t)rs_get_u16_le(res + i * 4u);
        int want = (int)i * 441 / 10 - 48;   /* 44.1 a frame, one input frame late */
        RT_ASSERT(v >= want - 2 && v <= want + 2 && rs_get_u16_le(res + i * 4u + 2u) == (uint16_t)v);
    }
    /* cut in small packets, the same number in all */
    s = (rs_rec_sound_t){ .rate = 48000u };
    size_t sum = 0u;
    for (size_t i = 0u; i < 441u; i += 7u) sum += rs_rec_sound_convert(&s, in + i * 2u, 7u, 1u, 44100u, res);
    RT_ASSERT(sum == n);
    return 0;
}

#ifndef _WIN32
#include "rs_cli_rec.h"

#include <sys/stat.h>
#include <unistd.h>

enum { RT_W = 160u, RT_H = 120u, RT_FPS = 20u, RT_MS = 3000u };

static uint8_t *rt_output(const char *cmd, size_t *size) {
    FILE *p = popen(cmd, "r");
    size_t cap = 4u << 20, n = 0u, r = 0u;
    uint8_t *b = malloc(cap);
    while (p != nullptr && b != nullptr && (r = fread(b + n, 1u, cap - n, p)) > 0u) n += r;
    if (p == nullptr || pclose(p) != 0) { free(b); return nullptr; }
    *size = n;
    return b;
}

/* Black and silent for 1 s, white with a tone for 1 s, then white and silent; no screen from 2.2 to
 * 2.6 s. `wait`: at the encoder's pace; else as fast as it goes, so that the queue fills. */
static int rt_record(const char *path, uint32_t src_rate, bool wait, rs_cli_rec_info_t *in) {
    char why[256] = "";
    rs_cli_enc_opts_t o = { .path = path, .w = RT_W, .h = RT_H, .fps = RT_FPS, .rate = 48000u };
    rs_cli_rec_t *r = rs_cli_rec_start(&o, why, sizeof(why));
    if (r == nullptr) { fprintf(stderr, "rt_record: %s\n", why); return 1; }
    static uint8_t px[RT_W * RT_H * 4];
    static uint8_t pcm[4 * 1920];
    uint64_t at = 0u;
    for (uint64_t ms = 0u; ms < RT_MS; ms += 10u) {
        memset(px, ms < 1000u ? 0 : 255, sizeof(px));
        if (ms >= 1000u && ms < 2000u) {
            size_t n = src_rate / 100u;
            for (size_t i = 0u; i < n; ++i, ++at) {
                uint16_t v = (uint16_t)(int16_t)(at * 880u / src_rate % 2u != 0u ? 9000 : -9000);   /* 440 Hz square */
                rs_put_u16_le(pcm + i * 4u, v);
                rs_put_u16_le(pcm + i * 4u + 2u, v);
            }
            rs_cli_rec_sound(r, ms, pcm, n * 4u, 2u, src_rate);
        } else {
            rs_cli_rec_sound_stopped(r);
        }
        rs_cli_rec_picture(r, ms, ms >= 2200u && ms < 2600u ? nullptr : px, RT_W * 4u, 0u, 0u);
        if (wait) usleep(2000);
    }
    rs_cli_rec_finish(r);
    rs_cli_rec_info(r, in);
    if (!rs_cli_rec_free(r, false, why, sizeof(why))) { fprintf(stderr, "rt_record: %s\n", why); return 1; }
    return 0;
}

static int rt_check(const char *path, bool exact) {
    char cmd[512];
    size_t n = 0u;
    snprintf(cmd, sizeof(cmd), "ffmpeg -v error -i %s -map 0:v -fps_mode passthrough -f rawvideo -pix_fmt gray pipe:1", path);
    uint8_t *v = rt_output(cmd, &n);
    RT_ASSERT(v != nullptr);
    size_t frame = RT_W * RT_H, first = SIZE_MAX, mid = frame / 2u + RT_W / 2u;
    bool ok = n == frame * RT_MS * RT_FPS / 1000u;
    if (!ok) fprintf(stderr, "rt_check: %zu pictures\n", n / frame);
    for (size_t i = 0u; ok && i < n / frame; ++i) {
        bool white = v[i * frame + mid] > 200u;
        if (white && first == SIZE_MAX) first = i;
        ok = white == (first != SIZE_MAX) && (white || v[i * frame + mid] < 40u);
    }
    free(v);
    RT_ASSERT(ok);
    size_t want = RT_FPS;   /* 1 s */
    if (exact && first != want) fprintf(stderr, "rt_check: white from picture %zu\n", first);
    RT_ASSERT(!exact || first == want);

    snprintf(cmd, sizeof(cmd), "ffmpeg -v error -i %s -map 0:a -f s16le -ac 1 -ar 48000 pipe:1", path);
    uint8_t *a = rt_output(cmd, &n);
    RT_ASSERT(a != nullptr);
    size_t frames = n / 2u, on = SIZE_MAX, off = 0u;
    for (size_t i = 0u; i < frames; ++i) {
        int s = (int16_t)rs_get_u16_le(a + i * 2u);
        if (s > 4000 || s < -4000) { if (on == SIZE_MAX) on = i; off = i; }
    }
    free(a);
    bool good = frames >= 48000u * 295u / 100u && frames <= 48000u * 31u / 10u && on >= 47000u && on <= 49000u && off >= 95000u && off <= 97500u;
    if (!good) fprintf(stderr, "rt_check: %zu frames of sound, tone from %zu to %zu\n", frames, on, off);
    RT_ASSERT(good);
    return 0;
}

static int test_rec_files(void) {
    static const char dir[] = "build/rec-check";
    (void)mkdir("build", 0777);
    (void)mkdir(dir, 0777);
    char path[128], why[256] = "";
    rs_cli_rec_info_t in;

    snprintf(path, sizeof(path), "%s/a.mp4", dir);
    RT_ASSERT(rt_record(path, 48000u, true, &in) == 0);
    RT_ASSERT(in.frames == RT_MS * RT_FPS / 1000u);
    if (rt_check(path, in.late == 0u) != 0) return 1;
    RT_ASSERT(rt_record(path, 44100u, true, &in) == 0);
    if (rt_check(path, in.late == 0u) != 0) return 1;

    /* 3 s in a moment: pictures are repeated, the length stays */
    RT_ASSERT(rt_record(path, 48000u, false, &in) == 0 && in.frames == RT_MS * RT_FPS / 1000u);
    if (rt_check(path, false) != 0) return 1;

    /* a file ffmpeg cannot write: told, not hung */
    rs_cli_enc_opts_t o = { .path = "build/rec-check/none/a.mp4", .w = RT_W, .h = RT_H, .fps = RT_FPS, .rate = 48000u };
    rs_cli_rec_t *r = rs_cli_rec_start(&o, why, sizeof(why));
    RT_ASSERT(r != nullptr);
    static uint8_t px[RT_W * RT_H * 4];
    for (uint64_t ms = 0u; ms < 1000u; ms += 50u) rs_cli_rec_picture(r, ms, px, RT_W * 4u, 0u, 0u);
    RT_ASSERT(!rs_cli_rec_free(r, false, why, sizeof(why)) && strstr(why, "ffmpeg") != nullptr);

    o.w = 15u;
    RT_ASSERT(rs_cli_rec_start(&o, why, sizeof(why)) == nullptr && strstr(why, "cannot be recorded") != nullptr);
    return 0;
}

/* A program of ours named ffmpeg: what it is given, and what happens when it hangs or is not there. */
static int test_rec_program(void) {
    char cwd[512], path[1024], why[256] = "";
    RT_ASSERT(getcwd(cwd, sizeof(cwd)) != nullptr);
    (void)mkdir("build", 0777);
    (void)mkdir("build/rec-fake", 0777);
    (void)remove("build/rec-fake/ready");
    FILE *f = fopen("build/rec-fake/ffmpeg", "w");
    RT_ASSERT(f != nullptr);
    fprintf(f, "#!/bin/sh\n"
               "case \"$*\" in *-encoders*) echo ' V....D mpeg4 x'; echo ' V....D libopenh264 x'; echo ' A....D aac x'; exit 0;; esac\n"
               "/usr/bin/env > '%s/build/rec-fake/env'\n"
               "printf '%%s\\n' \"$@\" > '%s/build/rec-fake/args'\n"
               ": > '%s/build/rec-fake/ready'\n"
               "exec /bin/sleep 100\n", cwd, cwd, cwd);
    fclose(f);
    RT_ASSERT(chmod("build/rec-fake/ffmpeg", 0755) == 0);
    char *old = strdup(getenv("PATH"));
    snprintf(path, sizeof(path), "%s/build/rec-fake", cwd);
    setenv("PATH", path, 1);
    setenv("RT_SECRET_PW", "hunter2-xyz", 1);
    rs_cli_enc_opts_t o = { .path = "-y; rm x.mp4", .w = RT_W, .h = RT_H, .fps = RT_FPS, .rate = 48000u, .hide_env = "RT_SECRET_PW" };
    rs_cli_rec_t *r = rs_cli_rec_start(&o, why, sizeof(why));
    bool ok = r != nullptr;
    static uint8_t px[RT_W * RT_H * 4];
    rs_cli_rec_info_t in = { 0 };
    if (ok) {
        rs_cli_rec_info(r, &in);
        for (uint64_t ms = 0u; ms < 5000u; ms += 50u) rs_cli_rec_picture(r, ms, px, RT_W * 4u, 0u, 0u);   /* never waits for it */
        for (int i = 0; i < 1000 && access("build/rec-fake/ready", F_OK) != 0; ++i) usleep(10000);   /* a busy machine starts it late */
        ok = access("build/rec-fake/ready", F_OK) == 0 && !rs_cli_rec_done(r) && !rs_cli_rec_free(r, true, why, sizeof(why)) && strstr(why, "in time") != nullptr;
    }
    setenv("PATH", "/nonexistent", 1);
    rs_cli_rec_t *none = rs_cli_rec_start(&o, why, sizeof(why));
    setenv("PATH", old, 1);
    unsetenv("RT_SECRET_PW");
    free(old);
    RT_ASSERT(ok);
    RT_ASSERT(strcmp(in.codec, "libopenh264") == 0);
    RT_ASSERT(none == nullptr && strstr(why, "not installed") != nullptr);
    size_t n = 0u;
    uint8_t *env = rt_output("cat build/rec-fake/env", &n);
    RT_ASSERT(env != nullptr && n > 0u);
    env[n] = 0u;
    ok = strstr((char *)env, "PATH=") != nullptr && strstr((char *)env, "RT_SECRET_PW") == nullptr && strstr((char *)env, "hunter2") == nullptr;
    free(env);
    RT_ASSERT(ok);
    RT_ASSERT(system("tail -n 1 build/rec-fake/args | grep -qxF 'file:-y; rm x.mp4'") == 0);
    return 0;
}
#endif

#ifndef _WIN32
#include "rs_cli_file.h"

/* RFC-0006 M-06: a directory and a file over the limit are errors; a pipe is read to its end. */
static int test_cli_read_file(void) {
    char dir[] = "/tmp/rubraspice_file_XXXXXX";
    RT_ASSERT(mkdtemp(dir) != nullptr);
    char path[64], cmd[256];
    snprintf(path, sizeof(path), "%s/f", dir);
    rs_cli_buf_t b = { 0 };
    bool ok = !rs_cli_read_file(dir, 1000u, &b) && b.ptr == nullptr && !rs_cli_read_file(path, 1000u, &b);
    static const size_t k[] = { 0u, 1u, 65535u, 65536u, 65537u, 200000u };
    for (size_t i = 0u; ok && i < sizeof(k) / sizeof(k[0]); ++i) {
        snprintf(cmd, sizeof(cmd), "head -c %zu /dev/zero > %s", k[i], path);
        ok = system(cmd) == 0 && rs_cli_read_file(path, 200000u, &b) && b.size == k[i];
        rs_cli_free(&b);
    }
    ok = ok && !rs_cli_read_file(path, 199999u, &b) && b.ptr == nullptr;
    snprintf(cmd, sizeof(cmd), "rm %s && mkfifo %s && (head -c 100000 /dev/zero > %s &)", path, path, path);
    ok = ok && system(cmd) == 0 && rs_cli_read_file(path, 200000u, &b) && b.size == 100000u;
    rs_cli_free(&b);
    unlink(path);
    rmdir(dir);
    RT_ASSERT(ok);
    return 0;
}
#endif

int test_rec_run_all(void) {
    if (test_rec_logic()) return 1;
#ifndef _WIN32
    if (test_cli_read_file()) return 1;
    if (test_rec_program()) return 1;
    if (system("ffmpeg -hide_banner -version >/dev/null 2>&1") != 0) {
        printf("rubraspice test_rec: SKIPPED recording to a file: no ffmpeg program\n");
        return 0;
    }
    if (test_rec_files()) return 1;
#endif
    printf("rubraspice test_rec: picture and sound clocks, NV12, recorded files read back, a hung and a missing encoder passed\n");
    return 0;
}
