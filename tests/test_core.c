/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_codec.h"
#include "proven_crypto.h"
#include "proven_net.h"

#include "rs_codec.h"
#include "rs_core.h"
#include "test_p1.h"
#include "test_p2.h"
#include "test_p3.h"
#include "test_p4.h"
#include "test_audio.h"
#include "test_multimon.h"
#include "test_sasl.h"
#include "test_security.h"
#include "test_usbredir.h"
#include "test_webdav_scard.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int test_version_and_u8str(void) {
    proven_u8str_view_t ver = rs_version_string();
    ASSERT_TRUE(ver.size > 0);
    ASSERT_TRUE(proven_u8str_view_eq(ver, PROVEN_LIT("0.2.2")) == 1);

    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_u8str_t res = proven_u8str_create_from_view(alloc, ver);
    ASSERT_TRUE(proven_is_ok(res.err));
    proven_u8str_t s = res.value;
    ASSERT_TRUE(proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("0.2.2")) == 1);
    proven_u8str_destroy(alloc, &s);

    /* RFC-0077: empty view size is 0 and full capacity fits without implicit NUL */
    proven_u8str_t empty_s = { 0 };
    ASSERT_TRUE(proven_u8str_as_view(&empty_s).size == 0u);
    proven_result_u8str_t exact_res = proven_u8str_create(alloc, 4u);
    ASSERT_TRUE(proven_is_ok(exact_res.err));
    proven_u8str_t exact_s = exact_res.value;
    ASSERT_TRUE(proven_is_ok(proven_u8str_append(&exact_s, PROVEN_LIT("abcd"))));
    ASSERT_TRUE(proven_u8str_as_view(&exact_s).size == 4u);
    ASSERT_TRUE(proven_u8str_view_eq(proven_u8str_as_view(&exact_s), PROVEN_LIT("abcd")) == 1);
    proven_u8str_destroy(alloc, &exact_s);
    return 0;
}

static int test_surface_validate(void) {
    size_t total = 0;
    const size_t quota = 64u * 1024u * 1024u;

    /* Valid 1920x1080 32-bit top-down primary surface */
    rs_surface_spec_t ok_top = {
        .width = 1920,
        .height = 1080,
        .stride = 1920 * 4,
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&ok_top, quota, &total) == PROVEN_OK);
    ASSERT_TRUE(total == (size_t)1920 * 1080u * 4u);

    /* Valid bottom-up DIB (negative stride) with row padding */
    rs_surface_spec_t ok_bottom = {
        .width = 1280,
        .height = 720,
        .stride = -(1280 * 4 + 64),
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&ok_bottom, quota, &total) == PROVEN_OK);
    ASSERT_TRUE(total == (size_t)(1280u * 4u + 64u) * 720u);

    /* Null out_total_bytes is allowed */
    ASSERT_TRUE(rs_surface_validate(&ok_top, quota, nullptr) == PROVEN_OK);

    /* Invalid arguments */
    ASSERT_TRUE(rs_surface_validate(nullptr, quota, &total) == PROVEN_ERR_INVALID_ARG);
    ASSERT_TRUE(rs_surface_validate(&ok_top, 0, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_zero_w = ok_top;
    bad_zero_w.width = 0;
    ASSERT_TRUE(rs_surface_validate(&bad_zero_w, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_zero_h = ok_top;
    bad_zero_h.height = 0;
    ASSERT_TRUE(rs_surface_validate(&bad_zero_h, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_bpp1 = ok_top;
    bad_bpp1.bytes_per_pixel = 1;
    ASSERT_TRUE(rs_surface_validate(&bad_bpp1, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_bpp3 = ok_top;
    bad_bpp3.bytes_per_pixel = 3;
    ASSERT_TRUE(rs_surface_validate(&bad_bpp3, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_zero_stride = ok_top;
    bad_zero_stride.stride = 0;
    ASSERT_TRUE(rs_surface_validate(&bad_zero_stride, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_int32_min = {
        .width = 1,
        .height = 1,
        .stride = INT32_MIN,
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&bad_int32_min, quota, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t bad_short_stride = {
        .width = 800,
        .height = 600,
        .stride = 800 * 4 - 4,
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&bad_short_stride, quota, &total) == PROVEN_ERR_INVALID_ARG);

    /* Quota overflow and 32-bit multiplication wraparound guard */
    ASSERT_TRUE(rs_surface_validate(&ok_top, 1024u * 1024u, &total) == PROVEN_ERR_OVERFLOW);

    /* Unchecked uint32_t (width * 4) would wrap 0x40000000 * 4 to 0; checked math rejects it. */
    rs_surface_spec_t wrap_width = {
        .width = 0x40000000u,
        .height = 4u,
        .stride = 4,
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&wrap_width, SIZE_MAX, &total) == PROVEN_ERR_INVALID_ARG);

    rs_surface_spec_t huge_total = {
        .width = 16384u,
        .height = 16384u,
        .stride = 16384 * 4,
        .bytes_per_pixel = 4,
    };
    ASSERT_TRUE(rs_surface_validate(&huge_total, quota, &total) == PROVEN_ERR_OVERFLOW);

    return 0;
}

static int test_codec_backend_selection(void) {
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_H264) == RS_CODEC_BACKEND_WIN_MF);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_VP8) == RS_CODEC_BACKEND_WIN_MF);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_VP9) == RS_CODEC_BACKEND_WIN_MF);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_JPEG) == RS_CODEC_BACKEND_WIN_WIC);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_MJPEG) == RS_CODEC_BACKEND_WIN_WIC);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_RAW) == RS_CODEC_BACKEND_BUILTIN_SW);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_QUIC) == RS_CODEC_BACKEND_BUILTIN_SW);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_LZ) == RS_CODEC_BACKEND_BUILTIN_SW);
    ASSERT_TRUE(rs_codec_preferred_backend(RS_CODEC_GLZ) == RS_CODEC_BACKEND_BUILTIN_SW);
    return 0;
}

static int test_proven_crypto_smoke(void) {
    /* Verify SHA-256 of "abc" matches FIPS 180-4 test vector */
    proven_byte_t digest[PROVEN_SHA256_SIZE] = { 0 };
    char hex[65] = { 0 };
    proven_sha256(proven_mem_view_from_u8(PROVEN_LIT("abc")), digest);
    proven_sha256_to_hex(digest, hex);
    ASSERT_TRUE(
        strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--live-p1") == 0) {
        return test_p1_run_live();
    }
    if (argc > 1 && strcmp(argv[1], "--live-p2") == 0) {
        return test_p2_run_live();
    }
    if (argc > 1 && strcmp(argv[1], "--live-soak") == 0) {
        uint32_t secs = 8u;
        if (argc > 2) {
            long parsed = strtol(argv[2], nullptr, 10);
            if (parsed >= 1 && parsed <= 3600) secs = (uint32_t)parsed;
        }
        return test_p3_run_live_soak(secs);
    }
    if (test_version_and_u8str() != 0) return 1;
    if (test_surface_validate() != 0) return 1;
    if (test_codec_backend_selection() != 0) return 1;
    if (test_proven_crypto_smoke() != 0) return 1;
    if (test_p1_run_all() != 0) return 1;
    if (test_p2_run_all() != 0) return 1;
    if (test_p3_run_all() != 0) return 1;
    if (test_p4_run_all() != 0) return 1;
    if (test_audio_run_all() != 0) return 1;
    if (test_multimon_run_all() != 0) return 1;
    if (test_webdav_scard_run_all() != 0) return 1;
    if (test_usbredir_run_all() != 0) return 1;
    if (test_sasl_run_all() != 0) return 1;
    if (test_security_run_all() != 0) return 1;
    printf("rubraspice test_core: all 11 test groups passed\n");
    return 0;
}
