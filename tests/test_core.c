/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_codec.h"
#include "proven_crypto.h"
#include "proven_net.h"

#include "rs_codec.h"
#include "rs_core.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_video.h"
#include "test_p1.h"
#include "test_p2.h"
#include "test_p3.h"
#include "test_p4.h"
#include "test_audio.h"
#include "test_multimon.h"
#include "test_sasl.h"
#include "test_script.h"
#include "test_ffmpeg.h"
#include "test_security.h"
#include "test_usbredir.h"
#include "test_tunnel.h"
#include "test_utcp.h"
#include "test_ws.h"
#include "test_rec.h"
#include "test_wg.h"
#include "test_wg_live.h"
#include "test_wg_conf.h"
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
    ASSERT_TRUE(proven_u8str_view_eq(ver, PROVEN_LIT("0.2.21")) == 1);

    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_u8str_t res = proven_u8str_create_from_view(alloc, ver);
    ASSERT_TRUE(proven_is_ok(res.err));
    proven_u8str_t s = res.value;
    ASSERT_TRUE(proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("0.2.21")) == 1);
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

/* Main-channel server message numbers must match upstream spice-protocol
 * spice/enums.h (MIGRATE_SWITCH_HOST=111, MIGRATE_END=112, NAME=113,
 * UUID=114, AGENT_CONNECTED_TOKENS=115). They were once off by two, so an
 * agent reconnect (115) was misread as NAME and the agent stayed "offline". */
static int test_main_msg_numbers(void) {
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_INIT == 103);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_AGENT_CONNECTED == 107);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED == 108);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_AGENT_DATA == 109);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_AGENT_TOKEN == 110);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_MIGRATE_SWITCH_HOST == 111);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_MIGRATE_END == 112);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_NAME == 113);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_UUID == 114);
    ASSERT_TRUE(RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS == 115);
    return 0;
}

/* Optional channels the server did not list are skipped, not linked into a
 * bare EOF. A VM with sound but no WebDAV port lists 1,2,3,4,5,6 only. */
static int test_channel_offered(void) {
    const rs_spice_channel_id_t list[] = {
        { .type = RS_SPICE_CH_MAIN, .id = 0 },     { .type = RS_SPICE_CH_DISPLAY, .id = 0 },
        { .type = RS_SPICE_CH_INPUTS, .id = 0 },   { .type = RS_SPICE_CH_CURSOR, .id = 0 },
        { .type = RS_SPICE_CH_PLAYBACK, .id = 0 }, { .type = RS_SPICE_CH_RECORD, .id = 0 },
        { .type = 200u, .id = 0 },
    };
    uint32_t m = rs_spice_channel_type_mask(list, sizeof(list) / sizeof(list[0]));
    ASSERT_TRUE(m == 0x7Eu);
    ASSERT_TRUE(rs_spice_channel_offered(true, m, RS_SPICE_CH_PLAYBACK));
    ASSERT_TRUE(rs_spice_channel_offered(true, m, RS_SPICE_CH_RECORD));
    ASSERT_TRUE(!rs_spice_channel_offered(true, m, RS_SPICE_CH_WEBDAV));
    ASSERT_TRUE(!rs_spice_channel_offered(true, m, RS_SPICE_CH_SMARTCARD));
    ASSERT_TRUE(!rs_spice_channel_offered(true, m, 200u));
    /* No list (old server or timeout): try every channel as before. */
    ASSERT_TRUE(rs_spice_channel_offered(false, 0u, RS_SPICE_CH_WEBDAV));
    ASSERT_TRUE(rs_spice_channel_type_mask(nullptr, 3u) == 0u);
    return 0;
}

/* Video codec negotiation: caps announce what can be decoded, the
 * preference puts H.264 first and MJPEG last, a stream's codec tells whether
 * the server has GStreamer encoders, and failing codecs are dropped. */
static int test_video_negotiation(void) {
    const uint32_t h264 = RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_H264);
    const uint32_t vp9 = RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_VP9);
    const uint32_t vp8 = RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_VP8);

    /* No Media Foundation decoder: MJPEG only, still with MULTI_CODEC. */
    uint32_t caps = rs_video_display_caps(0u);
    ASSERT_TRUE(caps == ((1u << RS_SPICE_DISPLAY_CAP_MULTI_CODEC) | (1u << RS_SPICE_DISPLAY_CAP_CODEC_MJPEG)));
    caps = rs_video_display_caps(h264 | vp9);
    ASSERT_TRUE((caps & (1u << RS_SPICE_DISPLAY_CAP_CODEC_H264)) != 0u);
    ASSERT_TRUE((caps & (1u << RS_SPICE_DISPLAY_CAP_CODEC_VP9)) != 0u);
    ASSERT_TRUE((caps & (1u << RS_SPICE_DISPLAY_CAP_CODEC_VP8)) == 0u);
    ASSERT_TRUE((caps & (1u << RS_SPICE_DISPLAY_CAP_CODEC_H265)) == 0u);

    uint8_t pref[8] = { 0 };
    size_t n = rs_video_preference(h264 | vp9 | vp8, 0u, pref, sizeof(pref));
    ASSERT_TRUE(n == 4u);
    ASSERT_TRUE(pref[0] == RS_SPICE_VIDEO_CODEC_H264 && pref[1] == RS_SPICE_VIDEO_CODEC_VP9 &&
                pref[2] == RS_SPICE_VIDEO_CODEC_VP8 && pref[3] == RS_SPICE_VIDEO_CODEC_MJPEG);
    n = rs_video_preference(h264 | vp9, h264, pref, sizeof(pref));
    ASSERT_TRUE(n == 2u && pref[0] == RS_SPICE_VIDEO_CODEC_VP9 && pref[1] == RS_SPICE_VIDEO_CODEC_MJPEG);
    n = rs_video_preference(0u, 0xffu, pref, sizeof(pref));
    ASSERT_TRUE(n == 1u && pref[0] == RS_SPICE_VIDEO_CODEC_MJPEG);
    ASSERT_TRUE(rs_video_preference(h264, 0u, pref, 1u) == 1u && pref[0] == RS_SPICE_VIDEO_CODEC_H264);

    uint8_t body[8] = { 0 };
    const uint8_t two[2] = { RS_SPICE_VIDEO_CODEC_H264, RS_SPICE_VIDEO_CODEC_MJPEG };
    ASSERT_TRUE(rs_spice_encode_preferred_video_codecs(two, 2u, body, sizeof(body)) == 3u);
    ASSERT_TRUE(body[0] == 2u && body[1] == RS_SPICE_VIDEO_CODEC_H264 && body[2] == RS_SPICE_VIDEO_CODEC_MJPEG);
    ASSERT_TRUE(rs_spice_encode_preferred_video_codecs(two, 0u, body, sizeof(body)) == 0u);
    ASSERT_TRUE(rs_spice_encode_preferred_video_codecs(two, 2u, body, 2u) == 0u);

    ASSERT_TRUE(rs_video_judge_stream(RS_SPICE_VIDEO_CODEC_H264, RS_SPICE_VIDEO_CODEC_H264) ==
                RS_VIDEO_VERDICT_SERVER_GST);
    ASSERT_TRUE(rs_video_judge_stream(RS_SPICE_VIDEO_CODEC_VP8, RS_SPICE_VIDEO_CODEC_H264) ==
                RS_VIDEO_VERDICT_SERVER_GST);
    ASSERT_TRUE(rs_video_judge_stream(RS_SPICE_VIDEO_CODEC_MJPEG, RS_SPICE_VIDEO_CODEC_H264) ==
                RS_VIDEO_VERDICT_SERVER_MJPEG);
    ASSERT_TRUE(rs_video_judge_stream(RS_SPICE_VIDEO_CODEC_MJPEG, RS_SPICE_VIDEO_CODEC_MJPEG) ==
                RS_VIDEO_VERDICT_MJPEG_ONLY);
    ASSERT_TRUE(rs_video_judge_stream(0u, RS_SPICE_VIDEO_CODEC_H264) == RS_VIDEO_VERDICT_NONE);

    ASSERT_TRUE(rs_video_should_drop(RS_SPICE_VIDEO_CODEC_H264, 3u, 0u, 3u));
    ASSERT_TRUE(!rs_video_should_drop(RS_SPICE_VIDEO_CODEC_H264, 3u, 1u, 3u));
    ASSERT_TRUE(!rs_video_should_drop(RS_SPICE_VIDEO_CODEC_H264, 2u, 0u, 3u));
    ASSERT_TRUE(!rs_video_should_drop(RS_SPICE_VIDEO_CODEC_MJPEG, 9u, 0u, 3u));

    /* A dropped codec that keeps coming is stuck; the frames still on their way after the drop are not. */
    {
        rs_video_stuck_t st = { 0 };
        uint64_t er[RS_VIDEO_CODEC_SLOTS] = { 0 };
        er[RS_SPICE_VIDEO_CODEC_H264] = 500u;
        ASSERT_TRUE(rs_video_stuck(&st, 0u, er, 1000u) == 0u);           /* not dropped */
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 2000u) == 0u);
        er[RS_SPICE_VIDEO_CODEC_H264] = 590u;
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 4999u) == 0u);         /* the server may still change */
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 60000u) == 0u);        /* it did: no new errors */
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 90000u) == 0u);
        er[RS_SPICE_VIDEO_CODEC_H264] = 599u;
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 90100u) == 0u);
        er[RS_SPICE_VIDEO_CODEC_H264] = 600u;
        ASSERT_TRUE(rs_video_stuck(&st, h264, er, 90200u) == RS_SPICE_VIDEO_CODEC_H264);
        /* dropped by another channel: this one has seen no stream of it, then does */
        st = (rs_video_stuck_t){ 0 };
        er[RS_SPICE_VIDEO_CODEC_H264] = 0u;
        ASSERT_TRUE(rs_video_stuck(&st, h264 | vp9, er, 10u) == 0u);
        er[RS_SPICE_VIDEO_CODEC_VP9] = 1u;
        ASSERT_TRUE(rs_video_stuck(&st, h264 | vp9, er, 5000u) == 0u);
        er[RS_SPICE_VIDEO_CODEC_VP9] = 11u;
        ASSERT_TRUE(rs_video_stuck(&st, h264 | vp9, er, 5100u) == RS_SPICE_VIDEO_CODEC_VP9);
    }

    char txt[64];
    ASSERT_TRUE(strcmp(rs_video_mask_text(vp8 | h264 | RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_MJPEG), txt, sizeof(txt)),
                       "H.264, VP8, MJPEG") == 0);
    ASSERT_TRUE(strcmp(rs_video_mask_text(0u, txt, sizeof(txt)), "none") == 0);
    ASSERT_TRUE(strcmp(rs_video_codec_name(RS_SPICE_VIDEO_CODEC_H265), "HEVC") == 0);
    char srv[160];
    ASSERT_TRUE(strcmp(rs_video_server_caps_text(0u, srv, sizeof(srv)),
                       "names no codecs; codec preference no; stream reports no") == 0);
    ASSERT_TRUE(strcmp(rs_video_server_caps_text((1u << RS_SPICE_DISPLAY_CAP_CODEC_MJPEG) |
                                                     (1u << RS_SPICE_DISPLAY_CAP_CODEC_H264) |
                                                     (1u << RS_SPICE_DISPLAY_CAP_STREAM_REPORT) |
                                                     (1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE),
                                                 srv, sizeof(srv)),
                       "can send H.264, MJPEG; codec preference yes; stream reports yes") == 0);
    ASSERT_TRUE(strstr(rs_video_verdict_text(RS_VIDEO_VERDICT_SERVER_GST), "GStreamer") != nullptr);
    ASSERT_TRUE(strstr(rs_video_verdict_text(RS_VIDEO_VERDICT_NONE), "unknown") != nullptr);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--live-p1") == 0) {
        return test_p1_run_live();
    }
    if (argc > 1 && strcmp(argv[1], "--live-wg") == 0) {
        return test_wg_run_live(argc, argv);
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
    if (test_main_msg_numbers() != 0) return 1;
    if (test_channel_offered() != 0) return 1;
    if (test_video_negotiation() != 0) return 1;
    if (test_utcp_run_all() != 0) return 1;
    if (test_tunnel_run_all() != 0) return 1;
    if (test_wg_conf_run_all() != 0) return 1;
    if (test_wg_run_all() != 0) return 1;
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
    if (test_script_run_all() != 0) return 1;
    if (test_ffmpeg_run_all() != 0) return 1;
    if (test_ws_run_all() != 0) return 1;
    if (test_rec_run_all() != 0) return 1;
    printf("rubraspice test_core: all test groups passed\n");
    return 0;
}
