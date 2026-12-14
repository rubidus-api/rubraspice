/* SPDX-License-Identifier: MIT */
#include "test_security.h"

#include "proven.h"
#include "rs_display.h"
#include "rs_img_decoders.h"
#include "rs_rsa_oaep.h"
#include "rs_settings.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_vdagent.h"
#include "rs_wire.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define SEC_ASSERT(expr)                                                          \
    do {                                                                          \
        if (!(expr)) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);       \
            return 1;                                                             \
        }                                                                         \
    } while (0)

static void sec_put_rect(uint8_t *p, int32_t top, int32_t left, int32_t bottom, int32_t right) {
    rs_put_i32_le(p + 0, top);
    rs_put_i32_le(p + 4, left);
    rs_put_i32_le(p + 8, bottom);
    rs_put_i32_le(p + 12, right);
}

static proven_err_t sec_mock_video_again(
    void *ctx,
    uint32_t stream_id,
    uint32_t codec_type,
    proven_mem_view_t payload,
    uint32_t width,
    uint32_t height,
    uint8_t *out_bgra,
    size_t out_size) {
    (void)ctx;
    (void)stream_id;
    (void)codec_type;
    (void)payload;
    (void)width;
    (void)height;
    (void)out_bgra;
    (void)out_size;
    return PROVEN_ERR_AGAIN;
}

static int test_c01_copy_bits_overflow_and_clip(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);

    uint8_t sc[20];
    rs_put_u32_le(sc + 0, 0u);
    rs_put_u32_le(sc + 4, 10u);
    rs_put_u32_le(sc + 8, 10u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);

    /* Case 1: dx = 0 - INT32_MAX (negative extreme), must clamp safely with no UB/OOB */
    uint8_t cb1[29];
    memset(cb1, 0, sizeof(cb1));
    rs_put_u32_le(cb1 + 0, 0u);
    sec_put_rect(cb1 + 4, 0, 0, 10, 10);
    cb1[20] = RS_SPICE_CLIP_NONE;
    rs_put_i32_le(cb1 + 21, INT32_MAX);
    rs_put_i32_le(cb1 + 25, 0);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb1, .size = sizeof(cb1) }) == PROVEN_OK);

    /* Case 2: base.box.left = -1, src_x = INT32_MAX -> dx = INT32_MIN overflow vector */
    uint8_t cb2[29];
    memset(cb2, 0, sizeof(cb2));
    rs_put_u32_le(cb2 + 0, 0u);
    sec_put_rect(cb2 + 4, 0, -1, 10, 10);
    cb2[20] = RS_SPICE_CLIP_NONE;
    rs_put_i32_le(cb2 + 21, INT32_MAX);
    rs_put_i32_le(cb2 + 25, INT32_MIN);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb2, .size = sizeof(cb2) }) == PROVEN_OK);

    /* Case 3: COPY_BITS respects base.clip */
    uint8_t white[34];
    memset(white, 0, sizeof(white));
    rs_put_u32_le(white + 0, 0u);
    sec_put_rect(white + 4, 0, 0, 2, 2);
    white[20] = RS_SPICE_CLIP_NONE;
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS,
        (proven_mem_view_t){ .ptr = white, .size = sizeof(white) }) == PROVEN_OK);

    uint8_t cb_clip[20 + 1 + 4 + 8 + 4 + 16];
    memset(cb_clip, 0, sizeof(cb_clip));
    rs_put_u32_le(cb_clip + 0, 0u);
    sec_put_rect(cb_clip + 4, 4, 4, 6, 6);
    cb_clip[20] = RS_SPICE_CLIP_RECTS;
    rs_put_u32_le(cb_clip + 21, 33u); /* SpiceClip.rects_off */
    rs_put_i32_le(cb_clip + 25, 0);   /* src_x */
    rs_put_i32_le(cb_clip + 29, 0);   /* src_y */
    rs_put_u32_le(cb_clip + 33, 1u);  /* num_rects */
    sec_put_rect(cb_clip + 37, 4, 4, 5, 5); /* Only (4,4) inside clip */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb_clip, .size = sizeof(cb_clip) }) == PROVEN_OK);

    const rs_surface_t *prim = rs_display_primary(&st);
    SEC_ASSERT(prim != nullptr);
    SEC_ASSERT(rs_get_u32_le(prim->pixels + (4u * 10u + 4u) * 4u) == 0xffffffffu);
    SEC_ASSERT(rs_get_u32_le(prim->pixels + (4u * 10u + 5u) * 4u) == 0u);

    rs_display_destroy(&st);
    return 0;
}

static int test_c02_quic_cross_line_rle(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    /* 2x3 GRAY image where row 1 triggers RLE runlen=3 spilling across scanline to y=2, x=0 */
    uint8_t quic[28] = { 0 };
    rs_put_u32_le(quic + 0, 0x43495551u); /* "QUIC" */
    rs_put_u32_le(quic + 4, 0u);
    rs_put_u32_le(quic + 8, 1u);          /* RS_QUIC_TYPE_GRAY */
    rs_put_u32_le(quic + 12, 2u);         /* width */
    rs_put_u32_le(quic + 16, 3u);         /* height */
    rs_put_u32_le(quic + 20, 0xfd400000u);

    uint8_t out[2u * 3u * 4u];
    memset(out, 0x5au, sizeof(out));
    SEC_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = quic, .size = sizeof(quic) },
        2u, 3u, out, sizeof(out)) == PROVEN_OK);
    for (size_t i = 0; i < 6u; ++i) {
        SEC_ASSERT(rs_get_u32_le(out + i * 4u) == 0xff000000u);
    }
    return 0;
}

static int test_c06_h06_h07_h08_display_hardening(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);
    st.decode_video_fn = sec_mock_video_again;

    uint8_t sc[20];
    rs_put_u32_le(sc + 0, 0u);
    rs_put_u32_le(sc + 4, 8u);
    rs_put_u32_le(sc + 8, 8u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);

    /* H-06: STREAM_CREATE < 56 bytes must be rejected (was 48 bytes -> 8B OOB read) */
    uint8_t stc55[55] = { 0 };
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc55, .size = sizeof(stc55) }) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t stc56[56] = { 0 };
    rs_put_u32_le(stc56 + 0, 0u);  /* surface_id */
    rs_put_u32_le(stc56 + 4, 1u);  /* stream id */
    rs_put_u32_le(stc56 + 12, RS_SPICE_VIDEO_CODEC_H264);
    rs_put_u32_le(stc56 + 24, 4u); /* stream_w */
    rs_put_u32_le(stc56 + 28, 4u); /* stream_h */
    sec_put_rect(stc56 + 40, 0, 0, 4, 4);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc56, .size = sizeof(stc56) }) == PROVEN_OK);

    /* C-06: PROVEN_ERR_AGAIN skips blit and does not count as unhandled */
    uint8_t sdata[16] = { 0 };
    rs_put_u32_le(sdata + 0, 1u); /* stream id */
    rs_put_u32_le(sdata + 8, 4u); /* data_size */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
        (proven_mem_view_t){ .ptr = sdata, .size = sizeof(sdata) }) == PROVEN_OK);
    SEC_ASSERT(st.stats.stream_frames == 0u);
    SEC_ASSERT(st.stats.unhandled_msgs == 0u);
    const rs_surface_t *prim = rs_display_primary(&st);
    SEC_ASSERT(prim != nullptr && rs_get_u32_le(prim->pixels) == 0u);

    /* H-07: DRAW_COPY with INT32_MIN box edge must not trigger signed overflow UB */
    uint8_t dcopy[57u + 22u];
    memset(dcopy, 0, sizeof(dcopy));
    rs_put_u32_le(dcopy + 0, 0u);
    sec_put_rect(dcopy + 4, 0, INT32_MIN, 4, 4);
    dcopy[20] = RS_SPICE_CLIP_NONE;
    uint32_t img_off = 57u;
    rs_put_u32_le(dcopy + 21, img_off);
    sec_put_rect(dcopy + 25, 0, 0, 8, 8);
    rs_put_u16_le(dcopy + 41, RS_SPICE_ROPD_OP_PUT);
    uint8_t *img = dcopy + img_off;
    rs_put_u64_le(img + 0, 1u);
    img[8] = RS_SPICE_IMAGE_TYPE_SURFACE;
    img[9] = 0u;
    rs_put_u32_le(img + 10, 8u);
    rs_put_u32_le(img + 14, 8u);
    rs_put_u32_le(img + 18, 0u); /* surface_id = 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = dcopy, .size = sizeof(dcopy) }) == PROVEN_OK);

    /* H-08: DRAW_FILL pattern with INT32_MIN pat_x/pat_y must not overflow */
    uint8_t dfill[49u + 22u];
    memset(dfill, 0, sizeof(dfill));
    rs_put_u32_le(dfill + 0, 0u);
    sec_put_rect(dfill + 4, 0, 0, 2, 2);
    dfill[20] = RS_SPICE_CLIP_NONE;
    dfill[21] = RS_SPICE_BRUSH_PATTERN;
    uint32_t pat_off = 49u; /* base(21) + brush(13) + rop/mask(15) */
    rs_put_u32_le(dfill + 22, pat_off);
    rs_put_i32_le(dfill + 26, INT32_MIN);
    rs_put_i32_le(dfill + 30, INT32_MIN);
    rs_put_u16_le(dfill + 34, RS_SPICE_ROPD_OP_PUT);
    uint8_t *pat = dfill + pat_off;
    rs_put_u64_le(pat + 0, 2u);
    pat[8] = RS_SPICE_IMAGE_TYPE_SURFACE;
    pat[9] = 0u;
    rs_put_u32_le(pat + 10, 8u);
    rs_put_u32_le(pat + 14, 8u);
    rs_put_u32_le(pat + 18, 0u); /* surface_id = 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = dfill, .size = sizeof(dfill) }) == PROVEN_OK);

    rs_display_destroy(&st);
    return 0;
}

static int test_h01_h04_h05_spice_conn_hardening(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* H-01: oversized password rejected before DNS/TCP/TLS */
    char long_pw[RS_SPICE_MAX_PASSWORD_LEN + 2];
    memset(long_pw, 'x', sizeof(long_pw) - 1u);
    long_pw[sizeof(long_pw) - 1u] = '\0';

    rs_spice_channel_t ch;
    memset(&ch, 0xaa, sizeof(ch)); /* H-04/H-03: deliberately unzeroed stack bytes */
    rs_spice_connect_options_t opt = {
        .host = PROVEN_LIT("127.0.0.1"),
        .port = 5900u,
        .use_tls = false,
        .allow_insecure_plaintext = true,
        .password = proven_u8str_view_from_cstr(long_pw),
    };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;
    SEC_ASSERT(rs_spice_channel_connect(alloc, &opt, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);
    rs_spice_channel_close(&ch);

    /* H-04: uninitialized rs_spice_channel_t passed to handshake_transport, then closed cleanly */
    proven_net_conn_t pair[2] = { 0 };
    if (proven_is_ok(proven_net_pair(&pair[0], &pair[1]))) {
        (void)proven_net_close(&pair[1]);
        rs_spice_channel_t uninit_ch;
        memset(&uninit_ch, 0x55, sizeof(uninit_ch));
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN,
        };
        proven_err_t herr = rs_spice_channel_handshake_transport(
            proven_net_conn_transport(&pair[0]),
            &hs,
            proven_net_deadline_in(50u),
            &uninit_ch,
            &lerr);
        SEC_ASSERT(!proven_is_ok(herr));
        uint64_t rxb = 0u, txb = 0u, rxm = 0u, txm = 0u;
        rs_spice_channel_get_stats(&uninit_ch, &rxb, &txb, &rxm, &txm);
        SEC_ASSERT(rxb == 0u && rxm == 0u);
        rs_spice_channel_close(&uninit_ch);
        (void)proven_net_close(&pair[0]);
    }

    /* H-05: parse_channels_list rejects n > cap with OUT_OF_BOUNDS while reporting total n */
    uint8_t cl[4 + 5 * 2] = { 0 };
    rs_put_u32_le(cl, 5u);
    for (uint8_t i = 0; i < 5u; ++i) {
        cl[4u + i * 2u] = (uint8_t)(i + 1u);
        cl[4u + i * 2u + 1u] = i;
    }
    rs_spice_channel_id_t small_list[2] = { 0 };
    size_t out_n = 0u;
    SEC_ASSERT(rs_spice_parse_channels_list(
        (proven_mem_view_t){ .ptr = cl, .size = sizeof(cl) },
        small_list, 2u, &out_n) == PROVEN_ERR_OUT_OF_BOUNDS);
    SEC_ASSERT(out_n == 5u);
    SEC_ASSERT(small_list[0].type == 1u && small_list[1].type == 2u);

    out_n = 0u;
    SEC_ASSERT(rs_spice_parse_channels_list(
        (proven_mem_view_t){ .ptr = cl, .size = sizeof(cl) },
        nullptr, 0u, &out_n) == PROVEN_ERR_OUT_OF_BOUNDS);
    SEC_ASSERT(out_n == 5u);

    return 0;
}

static int test_h09_h10_da_vdagent_and_settings(void) {
    char safe[64] = { 0 };

    /* H-09: Reject Windows DOS reserved device names */
    const char *reserved[] = {
        "CON", "con", "PRN", "AUX", "NUL", "COM1", "com9", "LPT1", "lpt9",
        "CON.txt", "nul.exe", "COM1 .dat", "../../aux.bat"
    };
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i) {
        SEC_ASSERT(rs_vdagent_sanitize_filename(
            proven_u8str_view_from_cstr(reserved[i]), safe, sizeof(safe)) == PROVEN_ERR_INVALID_ARG);
    }

    /* H-09: Strip Unicode Bidi RLO (U+202E = E2 80 AE) */
    const char bidi_raw[] = "invoice\xE2\x80\xAE" "fdp.exe";
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        proven_u8str_view_from_cstr(bidi_raw), safe, sizeof(safe)) == PROVEN_OK);
    SEC_ASSERT(strstr(safe, "\xE2\x80\xAE") == nullptr);

    /* H-09: Truncation stops on UTF-8 boundary (3-byte Hangul '가' = EA B0 80) */
    char small_utf8[5] = { 0 };
    const char ko[] = "a\xEA\xB0\x80\xEB\x82\x98";
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        proven_u8str_view_from_cstr(ko), small_utf8, sizeof(small_utf8)) == PROVEN_OK);
    SEC_ASSERT(strcmp(small_utf8, "a\xEA\xB0\x80") == 0);

    /* H-10: Duplicate invalid name=.. must fail, NOT pass with empty out_name */
    const char dup_bad[] = "\x01\x00\x00\x00[vdagent-file-xfer]\nname=ok.txt\nname=..\nsize=10\n";
    uint32_t xid = 0u;
    char parsed_name[128] = { 0 };
    uint64_t fsz = 0u;
    SEC_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = (const uint8_t *)dup_bad, .size = sizeof(dup_bad) - 1u },
        &xid, parsed_name, sizeof(parsed_name), &fsz) == PROVEN_ERR_INVALID_FORMAT);

    /* D-A: download_policy default = ASK and roundtrips off/ask/auto */
    rs_global_settings_t gs;
    rs_settings_defaults(&gs);
    SEC_ASSERT(gs.download_policy == RS_DL_POLICY_ASK);
    gs.download_policy = RS_DL_POLICY_OFF;
    rs_profile_list_t plist;
    rs_profile_list_init(&plist);
    proven_u8str_t ini = { 0 };
    proven_allocator_t alloc = proven_heap_allocator();
    SEC_ASSERT(rs_config_format(&plist, &gs, alloc, &ini) == PROVEN_OK);
    rs_global_settings_t gs2;
    SEC_ASSERT(rs_config_parse(&plist, &gs2, proven_u8str_as_view(&ini)) == PROVEN_OK);
    SEC_ASSERT(gs2.download_policy == RS_DL_POLICY_OFF);
    proven_u8str_destroy(alloc, &ini);

    gs.download_policy = RS_DL_POLICY_AUTO;
    SEC_ASSERT(rs_config_format(&plist, &gs, alloc, &ini) == PROVEN_OK);
    SEC_ASSERT(rs_config_parse(&plist, &gs2, proven_u8str_as_view(&ini)) == PROVEN_OK);
    SEC_ASSERT(gs2.download_policy == RS_DL_POLICY_AUTO);
    proven_u8str_destroy(alloc, &ini);

    return 0;
}

int test_security_run_all(void) {
    if (test_c01_copy_bits_overflow_and_clip() != 0) return 1;
    if (test_c02_quic_cross_line_rle() != 0) return 1;
    if (test_c06_h06_h07_h08_display_hardening() != 0) return 1;
    if (test_h01_h04_h05_spice_conn_hardening() != 0) return 1;
    if (test_h09_h10_da_vdagent_and_settings() != 0) return 1;
    printf("rubraspice test_security: all RFC-0002 adversarial tests passed\n");
    return 0;
}
