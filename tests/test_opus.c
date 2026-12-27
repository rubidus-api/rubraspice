/* SPDX-License-Identifier: MIT */
#include "test_opus.h"

#include "proven.h"
#include "rs_opus.h"
#include "test_opus_samples.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OP_ASSERT(expr)                                                       \
    do {                                                                      \
        if (!(expr)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            return 1;                                                         \
        }                                                                     \
    } while (0)

enum { OP_N = sizeof(k_opus_tone) / sizeof(k_opus_tone[0]) };

static int16_t op_out[RS_OPUS_MAX_FRAMES * 2u];

/* Amplitude of `hz` in one channel, and of everything else (rms * sqrt 2). */
static void op_tone(const int16_t *pcm, size_t frames, uint32_t ch, uint32_t c, double rate, double hz, double *amp, double *rest) {
    double re = 0.0, im = 0.0, all = 0.0;
    for (size_t i = 0u; i < frames; ++i) {
        double v = pcm[i * ch + c], a = 2.0 * 3.14159265358979323846 * hz * (double)i / rate;
        re += v * cos(a);
        im += v * sin(a);
        all += v * v;
    }
    double n = (double)frames;
    *amp = 2.0 * sqrt(re * re + im * im) / n;
    double left = 2.0 * all / n - *amp * *amp;
    *rest = left > 0.0 ? sqrt(left) : 0.0;
}

/* Packets another libopus made come out as the tone that went in. */
static int test_opus_known(void) {
    rs_opus_t d = { 0 };
    int16_t pcm[480u * 2u * 8u];   /* the last 8 packets: the first ones hold the encoder's start */
    size_t at = 0u;
    for (size_t i = 0u; i < OP_N; ++i) {
        proven_mem_view_t p = { .ptr = k_opus_tone[i].data, .size = k_opus_tone[i].size };
        OP_ASSERT(rs_opus_decode(&d, proven_heap_allocator(), 48000u, 2u, p, op_out) == 480u);
        if (i >= OP_N - 8u) { memcpy(pcm + at, op_out, 480u * 4u); at += 480u * 2u; }
    }
    for (uint32_t c = 0u; c < 2u; ++c) {
        double amp, rest;
        op_tone(pcm, 480u * 8u, 2u, c, 48000.0, 1000.0, &amp, &rest);
        printf("  known packets, channel %u: 1 kHz at %.0f, the rest %.0f\n", (unsigned)c, amp, rest);
        OP_ASSERT(amp > 9000.0 && amp < 11000.0 && rest < 500.0);
    }
    rs_opus_close(&d);
    OP_ASSERT(d.st == nullptr);
    rs_opus_close(&d);
    return 0;
}

/* What we send decodes in the 480 frames spice-server has room for, at every rate it takes. */
static int test_opus_microphone(void) {
    static const uint32_t rates[] = { 8000u, 12000u, 16000u, 24000u, 48000u };
    proven_allocator_t al = proven_heap_allocator();
    rs_opus_t e = { 0 }, d = { 0 };   /* kept over the formats: each one makes a new state */
    for (size_t r = 0u; r < sizeof(rates) / sizeof(rates[0]); ++r) {
        for (uint32_t ch = 1u; ch <= 2u; ++ch) {
            uint32_t n = rs_opus_encode_frames(rates[r]);
            OP_ASSERT(n > 0u && n <= 480u);
            static int16_t in[480u * 2u], all[480u * 2u * 20u];
            size_t bytes = 0u;
            for (uint32_t k = 0u; k < 40u; ++k) {
                for (uint32_t i = 0u; i < n; ++i) {
                    double v = 8000.0 * sin(2.0 * 3.14159265358979323846 * 500.0 * (double)(k * n + i) / rates[r]);
                    for (uint32_t c = 0u; c < ch; ++c) in[i * ch + c] = (int16_t)(c == 0u ? v : v / 2.0);
                }
                uint8_t pkt[1500];
                size_t len = rs_opus_encode(&e, al, rates[r], ch, in, pkt, sizeof(pkt));
                OP_ASSERT(len > 0u);
                bytes += len;
                OP_ASSERT(rs_opus_decode(&d, al, rates[r], ch, (proven_mem_view_t){ .ptr = pkt, .size = len }, op_out) == n);
                if (k >= 20u) memcpy(all + (size_t)(k - 20u) * n * ch, op_out, (size_t)n * ch * 2u);
            }
            for (uint32_t c = 0u; c < ch; ++c) {
                double amp, rest, want = c == 0u ? 8000.0 : 4000.0;
                double tol = want * (rates[r] == 48000u ? 0.05 : 0.25);   /* few bits at the low rates; SPICE uses 48 kHz */
                op_tone(all, (size_t)n * 20u, ch, c, rates[r], 500.0, &amp, &rest);
                if (fabs(amp - want) > tol || rest > tol) {
                    fprintf(stderr, "  %u Hz, %u channels, channel %u: %.0f, the rest %.0f\n", (unsigned)rates[r], (unsigned)ch, (unsigned)c, amp, rest);
                }
                OP_ASSERT(fabs(amp - want) <= tol && rest <= tol);
            }
            if (rates[r] == 48000u && ch == 2u) {
                printf("  48 kHz stereo: %zu kbit/s instead of 1536\n", bytes * 8u / 400u);
                OP_ASSERT(bytes * 8u / 400u < 200u);
            }
        }
    }
    rs_opus_close(&e);
    rs_opus_close(&d);
    return 0;
}

static int test_opus_refused(void) {
    proven_allocator_t al = proven_heap_allocator();
    rs_opus_t d = { 0 };
    static uint8_t big[RS_OPUS_MAX_PACKET + 1u];
    proven_mem_view_t ok = { .ptr = k_opus_tone[0].data, .size = k_opus_tone[0].size };
    OP_ASSERT(rs_opus_decode(&d, al, 44100u, 2u, ok, op_out) == 0u && d.st == nullptr);
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 3u, ok, op_out) == 0u);
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 0u, ok, op_out) == 0u);
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 2u, (proven_mem_view_t){ .ptr = big, .size = 0u }, op_out) == 0u);
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 2u, (proven_mem_view_t){ .ptr = big, .size = sizeof(big) }, op_out) == 0u);
    const uint8_t bad[] = { 0xffu, 0xffu, 0xffu };   /* 63 frames of 20 ms: longer than a packet may be */
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 2u, (proven_mem_view_t){ .ptr = bad, .size = sizeof(bad) }, op_out) == 0u);
    OP_ASSERT(rs_opus_decode(&d, al, 48000u, 2u, ok, op_out) == 480u);   /* and it goes on after that */

    /* Broken packets: in range, whatever they say (the sanitizers watch). Exact-size copies. */
    uint32_t x = 2463534242u, good = 0u;
    for (uint32_t k = 0u; k < 6000u; ++k) {
        const uint8_t *src = k_opus_tone[k % OP_N].data;
        size_t n = k_opus_tone[k % OP_N].size;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        if (k % 3u == 0u) n = 1u + x % n;
        uint8_t *p = malloc(n);
        OP_ASSERT(p != nullptr);
        memcpy(p, src, n);
        for (uint32_t m = 0u; m < 1u + k % 6u; ++m) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            p[m == 0u && (k & 1u) != 0u ? 0u : x % n] = (uint8_t)(x >> 16);
        }
        size_t got = rs_opus_decode(&d, al, 48000u, 2u, (proven_mem_view_t){ .ptr = p, .size = n }, op_out);
        free(p);
        OP_ASSERT(got <= RS_OPUS_MAX_FRAMES);
        good += got > 0u;
    }
    printf("  6000 broken packets: %u decoded to something, none out of range\n", (unsigned)good);
    rs_opus_close(&d);
    return 0;
}

int test_opus_run_all(void) {
    if (test_opus_known() != 0) return 1;
    if (test_opus_microphone() != 0) return 1;
    if (test_opus_refused() != 0) return 1;
    printf("rubraspice test_opus: known packets, both directions at every rate, broken packets passed\n");
    return 0;
}
