/* SPDX-License-Identifier: MIT */
#include "test_security.h"

#include "proven.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_img_decoders.h"
#include "rs_inputs.h"
#include "rs_rsa_oaep.h"
#include "rs_settings.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_vdagent.h"
#include "rs_win_name.h"
#include "rs_wire.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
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
    rs_put_u32_le(cb_clip + 21, 1u);  /* num_rects, rects inline */
    sec_put_rect(cb_clip + 25, 4, 4, 5, 5); /* Only (4,4) inside clip */
    rs_put_i32_le(cb_clip + 41, 0);   /* src_x */
    rs_put_i32_le(cb_clip + 45, 0);   /* src_y */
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
    /* 4x2 GRAY image where row 1 triggers RLE at x=3 (max_run = 1), but bitstream has an over-long RLE (>= 2) */
    uint8_t quic[28] = { 0 };
    rs_put_u32_le(quic + 0, 0x43495551u); /* "QUIC" */
    rs_put_u32_le(quic + 4, 0u);
    rs_put_u32_le(quic + 8, 1u);          /* RS_QUIC_TYPE_GRAY */
    rs_put_u32_le(quic + 12, 4u);         /* width */
    rs_put_u32_le(quic + 16, 2u);         /* height */
    rs_put_u32_le(quic + 20, 0x80ffffffu);

    uint8_t out[4u * 2u * 4u];
    memset(out, 0x5au, sizeof(out));
    SEC_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = quic, .size = sizeof(quic) },
        4u, 2u, out, sizeof(out)) == PROVEN_ERR_INVALID_FORMAT);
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

    /* SPICE v2 STREAM_CREATE < 51 bytes must be rejected; 51 bytes with CLIP_NONE accepted */
    uint8_t stc50[50] = { 0 };
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc50, .size = sizeof(stc50) }) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t stc51[51] = { 0 };
    rs_put_u32_le(stc51 + 0, 0u);  /* surface_id */
    rs_put_u32_le(stc51 + 4, 1u);  /* stream id */
    stc51[8] = 0u;                 /* flags */
    stc51[9] = RS_SPICE_VIDEO_CODEC_H264;
    rs_put_u32_le(stc51 + 18, 4u); /* stream_w */
    rs_put_u32_le(stc51 + 22, 4u); /* stream_h */
    rs_put_u32_le(stc51 + 26, 4u); /* src_w */
    rs_put_u32_le(stc51 + 30, 4u); /* src_h */
    sec_put_rect(stc51 + 34, 0, 0, 4, 4);
    stc51[50] = RS_SPICE_CLIP_NONE;
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc51, .size = sizeof(stc51) }) == PROVEN_OK);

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

typedef struct {
    uint32_t destroyed_ids[16];
    size_t   destroy_count;
    size_t   destroy_all_count;
} sec_stream_cb_ctx_t;

static void sec_on_stream_destroy(void *vctx, uint32_t stream_id) {
    sec_stream_cb_ctx_t *ctx = (sec_stream_cb_ctx_t *)vctx;
    if (ctx->destroy_count < 16u) {
        ctx->destroyed_ids[ctx->destroy_count] = stream_id;
    }
    ++ctx->destroy_count;
}

static void sec_on_stream_destroy_all(void *vctx) {
    sec_stream_cb_ctx_t *ctx = (sec_stream_cb_ctx_t *)vctx;
    ++ctx->destroy_all_count;
}

static proven_err_t sec_stub_jpeg_solid(
    void *vctx,
    proven_mem_view_t jpeg_bytes,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    (void)vctx;
    (void)jpeg_bytes;
    if (out_size < (size_t)expected_w * (size_t)expected_h * 4u) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    for (uint32_t y = 0u; y < expected_h; ++y) {
        for (uint32_t x = 0u; x < expected_w; ++x) {
            size_t o = ((size_t)y * (size_t)expected_w + (size_t)x) * 4u;
            out_bgra[o + 0u] = (uint8_t)(0x10u + y * 0x20u + x);
            out_bgra[o + 1u] = 0x55u;
            out_bgra[o + 2u] = 0x99u;
            out_bgra[o + 3u] = 0xffu;
        }
    }
    return PROVEN_OK;
}

typedef struct {
    uint32_t types[4];
    uint32_t sizes[4];
    uint8_t  first_byte[4];
    size_t   count;
} sec_vd_cb_ctx_t;

static proven_err_t sec_on_vd_msg(
    void *vctx,
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    (void)opaque;
    sec_vd_cb_ctx_t *ctx = (sec_vd_cb_ctx_t *)vctx;
    if (ctx->count < 4u) {
        ctx->types[ctx->count] = type;
        ctx->sizes[ctx->count] = (uint32_t)payload.size;
        ctx->first_byte[ctx->count] = (payload.size > 0u && payload.ptr != nullptr) ? payload.ptr[0] : 0u;
    }
    ++ctx->count;
    return PROVEN_OK;
}

static size_t sec_build_glz_hdr(
    uint8_t *dst,
    uint8_t type_byte,
    uint32_t w,
    uint32_t h,
    uint32_t stride,
    uint64_t id,
    uint32_t win_head_dist) {
    dst[0] = ' '; dst[1] = ' '; dst[2] = 'Z'; dst[3] = 'L';
    dst[4] = 0u; dst[5] = 1u; dst[6] = 0u; dst[7] = 0u;
    dst[8] = type_byte;
    dst[9] = (uint8_t)(w >> 24); dst[10] = (uint8_t)(w >> 16);
    dst[11] = (uint8_t)(w >> 8); dst[12] = (uint8_t)w;
    dst[13] = (uint8_t)(h >> 24); dst[14] = (uint8_t)(h >> 16);
    dst[15] = (uint8_t)(h >> 8); dst[16] = (uint8_t)h;
    dst[17] = (uint8_t)(stride >> 24); dst[18] = (uint8_t)(stride >> 16);
    dst[19] = (uint8_t)(stride >> 8); dst[20] = (uint8_t)stride;
    for (int i = 0; i < 8; ++i) {
        dst[21 + i] = (uint8_t)(id >> ((7 - i) * 8));
    }
    dst[29] = (uint8_t)(win_head_dist >> 24);
    dst[30] = (uint8_t)(win_head_dist >> 16);
    dst[31] = (uint8_t)(win_head_dist >> 8);
    dst[32] = (uint8_t)win_head_dist;
    return 33u;
}

static int test_r2_glz_and_bitmap(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_glz_dict_t dict;
    rs_glz_dict_init(&dict, 1024u * 1024u);

    /* D-B / M-17: Image #1 (2x2 RGB32, top_down=0, id=1, win_head_dist=0) */
    uint8_t msg1[128] = { 0 };
    uint8_t *b1 = msg1 + 4u;
    size_t p1 = sec_build_glz_hdr(b1, 8u, 2u, 2u, 8u, 1u, 0u);
    b1[p1++] = 2u; /* literal run of 3 pixels */
    b1[p1++] = 10u; b1[p1++] = 20u; b1[p1++] = 30u;
    b1[p1++] = 40u; b1[p1++] = 50u; b1[p1++] = 60u;
    b1[p1++] = 70u; b1[p1++] = 80u; b1[p1++] = 90u;
    b1[p1++] = 0x20u; /* len=1, pixel_flag=0, ofs=1 (pixel_ofs=0) -> repeats (70,80,90) */
    b1[p1++] = 0x00u;
    b1[p1++] = 0x00u;
    rs_put_u32_le(msg1, (uint32_t)p1);

    uint8_t out1[16] = { 0 };
    SEC_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 1u,
        (proven_mem_view_t){ .ptr = msg1, .size = 4u + p1 },
        0u, 2u, 2u, &dict, out1, sizeof(out1)) == PROVEN_OK);
    const uint8_t exp1[16] = {
        70u, 80u, 90u, 255u,  70u, 80u, 90u, 255u,
        10u, 20u, 30u, 255u,  40u, 50u, 60u, 255u,
    };
    SEC_ASSERT(memcmp(out1, exp1, sizeof(exp1)) == 0);
    const rs_glz_entry_t *e1 = rs_glz_dict_find(&dict, 1u);
    SEC_ASSERT(e1 != nullptr && e1->bgra != nullptr);
    SEC_ASSERT(e1->bgra[0] == 10u && e1->bgra[4] == 40u); /* wire order preserved in dict */

    /* Image #2 (2x2 RGB32, top_down=1, id=2, win_head_dist=1) referencing id=1 via short+medium ofs */
    uint8_t msg2[128] = { 0 };
    uint8_t *b2 = msg2 + 4u;
    size_t p2 = sec_build_glz_hdr(b2, 8u | 0x10u, 2u, 2u, 8u, 2u, 1u);
    /* Short pixel offset (pixel_flag=0): len=2, pixel_ofs=1, image_flag=0, image_dist=1 */
    b2[p2++] = (2u << 5) | 1u;
    b2[p2++] = 0x00u;
    b2[p2++] = 0x01u;
    /* Medium pixel offset (pixel_flag=1): len=2, pixel_ofs=0, image_flag=1, image_dist=1 */
    b2[p2++] = (2u << 5) | 0x10u | 0u;
    b2[p2++] = 0x00u;
    b2[p2++] = (1u << 6);
    b2[p2++] = 0x01u;
    rs_put_u32_le(msg2, (uint32_t)p2);

    uint8_t out2[16] = { 0 };
    SEC_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 2u,
        (proven_mem_view_t){ .ptr = msg2, .size = 4u + p2 },
        0u, 2u, 2u, &dict, out2, sizeof(out2)) == PROVEN_OK);
    const uint8_t exp2[16] = {
        40u, 50u, 60u, 255u,  70u, 80u, 90u, 255u,
        10u, 20u, 30u, 255u,  40u, 50u, 60u, 255u,
    };
    SEC_ASSERT(memcmp(out2, exp2, sizeof(exp2)) == 0);

    /* Image #3 (1x1 id=5, win_head_dist=1 -> min_keep=4 evicts id=1 & id=2) + ID dedup */
    uint8_t msg3[64] = { 0 };
    uint8_t *b3 = msg3 + 4u;
    size_t p3 = sec_build_glz_hdr(b3, 8u | 0x10u, 1u, 1u, 4u, 5u, 1u);
    b3[p3++] = 0u;
    b3[p3++] = 1u; b3[p3++] = 2u; b3[p3++] = 3u;
    rs_put_u32_le(msg3, (uint32_t)p3);

    uint8_t out3[4] = { 0 };
    SEC_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 5u,
        (proven_mem_view_t){ .ptr = msg3, .size = 4u + p3 },
        0u, 1u, 1u, &dict, out3, sizeof(out3)) == PROVEN_OK);
    SEC_ASSERT(rs_glz_dict_find(&dict, 1u) == nullptr);
    SEC_ASSERT(rs_glz_dict_find(&dict, 2u) == nullptr);
    SEC_ASSERT(rs_glz_dict_find(&dict, 5u) != nullptr);
    SEC_ASSERT(dict.total_bytes == 4u);

    SEC_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 5u,
        (proven_mem_view_t){ .ptr = msg3, .size = 4u + p3 },
        0u, 1u, 1u, &dict, out3, sizeof(out3)) == PROVEN_OK);
    SEC_ASSERT(dict.total_bytes == 4u);

    rs_glz_dict_reset(alloc, &dict);

    /* L-08: PAL_FROM_CACHE returns UNSUPPORTED */

    uint8_t bmp_pal_cache[32] = { 0 };
    bmp_pal_cache[0] = RS_SPICE_BITMAP_FMT_8BIT;
    bmp_pal_cache[1] = RS_SPICE_BITMAP_FLAG_PAL_FROM_CACHE;
    rs_put_u32_le(bmp_pal_cache + 2, 1u);
    rs_put_u32_le(bmp_pal_cache + 6, 1u);
    rs_put_u32_le(bmp_pal_cache + 10, 1u);
    uint8_t bmp_out[4] = { 0 };
    SEC_ASSERT(rs_decode_bitmap(
        (proven_mem_view_t){ .ptr = bmp_pal_cache, .size = sizeof(bmp_pal_cache) },
        0u, 1u, 1u, bmp_out, sizeof(bmp_out)) == PROVEN_ERR_UNSUPPORTED);
    return 0;
}

static int test_r2_quic_and_rsa(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* M-09: corr_buf quota > 64 MiB must fail with OVERFLOW */
    uint32_t huge_w = 2097153u;
    size_t huge_out_sz = (size_t)huge_w * 4u;
    proven_result_mem_mut_t huge_buf = alloc.alloc_fn(alloc.ctx, huge_out_sz, 16u);
    SEC_ASSERT(proven_is_ok(huge_buf.err));
    uint8_t qhdr_ov[24] = { 0 };
    qhdr_ov[0] = 'Q'; qhdr_ov[1] = 'U'; qhdr_ov[2] = 'I'; qhdr_ov[3] = 'C';
    rs_put_u32_le(qhdr_ov + 8, 5u); /* RGBA: 4 channels */
    rs_put_u32_le(qhdr_ov + 12, huge_w);
    rs_put_u32_le(qhdr_ov + 16, 1u);
    proven_err_t qerr = rs_decode_quic(
        alloc, (proven_mem_view_t){ .ptr = qhdr_ov, .size = sizeof(qhdr_ov) },
        huge_w, 1u, huge_buf.value.ptr, huge_out_sz);
    alloc.free_fn(alloc.ctx, huge_buf.value.ptr);
    SEC_ASSERT(qerr == PROVEN_ERR_OVERFLOW);

    /* M-10: 24-byte truncated QUIC stream exits inside pixel loop */
    uint32_t dos_w = 1024u;
    uint8_t dos_out[1024u * 4u] = { 0 };
    uint8_t qhdr_dos[24] = { 0 };
    qhdr_dos[0] = 'Q'; qhdr_dos[1] = 'U'; qhdr_dos[2] = 'I'; qhdr_dos[3] = 'C';
    rs_put_u32_le(qhdr_dos + 8, 1u); /* GRAY */
    rs_put_u32_le(qhdr_dos + 12, dos_w);
    rs_put_u32_le(qhdr_dos + 16, 1u);
    SEC_ASSERT(rs_decode_quic(
        alloc, (proven_mem_view_t){ .ptr = qhdr_dos, .size = sizeof(qhdr_dos) },
        dos_w, 1u, dos_out, sizeof(dos_out)) == PROVEN_ERR_INVALID_FORMAT);

    /* M-11: xlatL2U odd-symbol negative residuals (-1 -> sym 1, -2 -> sym 3) */
    uint8_t qneg[24] = { 0 };
    qneg[0] = 'Q'; qneg[1] = 'U'; qneg[2] = 'I'; qneg[3] = 'C';
    rs_put_u32_le(qneg + 8, 1u);  /* GRAY */
    rs_put_u32_le(qneg + 12, 4u); /* width = 4 */
    rs_put_u32_le(qneg + 16, 1u); /* height = 1 */
    rs_put_u32_le(qneg + 20, 0x828a8198u);
    uint8_t qneg_out[16] = { 0 };
    SEC_ASSERT(rs_decode_quic(
        alloc, (proven_mem_view_t){ .ptr = qneg, .size = sizeof(qneg) },
        4u, 1u, qneg_out, sizeof(qneg_out)) == PROVEN_OK);
    SEC_ASSERT(qneg_out[0] == 1u && qneg_out[4] == 6u &&
               qneg_out[8] == 5u && qneg_out[12] == 3u);

    /* M-02: Constant-time RSA encrypt rejects invalid args safely & checks repeatability */
    static const uint8_t spki_kat[162] = {
        0x30, 0x81, 0x9f, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01,
        0x05, 0x00, 0x03, 0x81, 0x8d, 0x00, 0x30, 0x81, 0x89, 0x02, 0x81, 0x81, 0x00, 0xcb, 0xd1, 0x7c,
        0xc4, 0xfe, 0x94, 0xe3, 0x6c, 0xaf, 0xa4, 0xcf, 0x2b, 0xc0, 0xf6, 0xe6, 0x78, 0x57, 0x20, 0xa2,
        0xb8, 0xe2, 0xaa, 0xa0, 0x8c, 0x94, 0x2f, 0x48, 0x21, 0x92, 0xac, 0x55, 0x2e, 0x67, 0x56, 0xcd,
        0xba, 0x17, 0xcf, 0xb1, 0x64, 0x32, 0x97, 0x21, 0x37, 0xa2, 0x6a, 0x4b, 0xdc, 0x54, 0x6d, 0xa0,
        0x49, 0x01, 0x38, 0x1e, 0x82, 0xaf, 0xc2, 0xa3, 0xc5, 0xd9, 0x9d, 0xac, 0xd8, 0xa5, 0x97, 0x8b,
        0x36, 0xd5, 0x41, 0xe7, 0x54, 0x69, 0x12, 0x9b, 0x91, 0x41, 0xd7, 0xe3, 0x79, 0x05, 0x3d, 0xfb,
        0x2f, 0x0b, 0x4f, 0x4a, 0x10, 0xf3, 0x95, 0x9c, 0xe7, 0xdd, 0x6d, 0x7a, 0x58, 0x06, 0x6a, 0x35,
        0xde, 0xfe, 0x2d, 0x45, 0xb3, 0x9c, 0x64, 0xef, 0xda, 0x25, 0xbb, 0xc7, 0x67, 0xd6, 0xe6, 0x9b,
        0x57, 0x42, 0x31, 0xe9, 0xce, 0xaa, 0xad, 0xb6, 0x74, 0x71, 0x62, 0x51, 0x49, 0x02, 0x03, 0x01,
        0x00, 0x01,
    };
    uint8_t seed0[RS_OAEP_SHA1_SEED_BYTES];
    uint8_t seedF[RS_OAEP_SHA1_SEED_BYTES];
    memset(seed0, 0x00, sizeof(seed0));
    memset(seedF, 0xff, sizeof(seedF));
    uint8_t c0a[RS_RSA1024_BYTES], c0b[RS_RSA1024_BYTES], cF[RS_RSA1024_BYTES];
    const uint8_t pw[] = "pw";
    SEC_ASSERT(rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = spki_kat, .size = sizeof(spki_kat) },
        (proven_mem_view_t){ .ptr = pw, .size = sizeof(pw) }, seed0, c0a) == PROVEN_OK);
    SEC_ASSERT(rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = spki_kat, .size = sizeof(spki_kat) },
        (proven_mem_view_t){ .ptr = pw, .size = sizeof(pw) }, seed0, c0b) == PROVEN_OK);
    SEC_ASSERT(rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = spki_kat, .size = sizeof(spki_kat) },
        (proven_mem_view_t){ .ptr = pw, .size = sizeof(pw) }, seedF, cF) == PROVEN_OK);
    SEC_ASSERT(memcmp(c0a, c0b, sizeof(c0a)) == 0);
    SEC_ASSERT(memcmp(c0a, cF, sizeof(c0a)) != 0);
    return 0;
}

typedef struct {
    size_t   count;
    uint16_t types[4];
    uint32_t sizes[4];
    uint8_t  first_byte[4];
} sec_dispatch_cap_t;

static proven_err_t sec_capture_submsg_cb(void *ctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    sec_dispatch_cap_t *c = (sec_dispatch_cap_t *)ctx;
    if (c->count < 4u) {
        c->types[c->count] = sub_type;
        c->sizes[c->count] = (uint32_t)sub_body.size;
        c->first_byte[c->count] = (sub_body.size > 0u && sub_body.ptr != nullptr) ? sub_body.ptr[0] : 0u;
    }
    ++c->count;
    return PROVEN_OK;
}

static proven_err_t sec_dummy_submsg_cb(void *ctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    (void)ctx;
    (void)sub_type;
    (void)sub_body;
    return PROVEN_OK;
}

static int test_r2_protocol_msg_list_and_ack(void) {
    /* M-01: Overlapping offsets -> INVALID_FORMAT */
    uint8_t ov_list[20] = { 0 };
    rs_put_u16_le(ov_list + 0, 2u);
    rs_put_u32_le(ov_list + 2, 10u);
    rs_put_u32_le(ov_list + 6, 10u);
    rs_put_u16_le(ov_list + 10, 1u);
    rs_put_u32_le(ov_list + 12, 2u);
    SEC_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = ov_list, .size = sizeof(ov_list) },
        sec_dummy_submsg_cb, nullptr) == PROVEN_ERR_INVALID_FORMAT);

    /* M-01: Offset pointing inside header/table -> INVALID_FORMAT */
    uint8_t hdr_alias[16] = { 0 };
    rs_put_u16_le(hdr_alias + 0, 1u);
    rs_put_u32_le(hdr_alias + 2, 2u); /* < hdr_bytes (6) */
    SEC_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = hdr_alias, .size = sizeof(hdr_alias) },
        sec_dummy_submsg_cb, nullptr) == PROVEN_ERR_INVALID_FORMAT);

    /* M-01: Nested RS_SPICE_MSG_LIST -> INVALID_FORMAT */
    uint8_t nested_list[16] = { 0 };
    rs_put_u16_le(nested_list + 0, 1u);
    rs_put_u32_le(nested_list + 2, 6u);
    rs_put_u16_le(nested_list + 6, RS_SPICE_MSG_LIST);
    rs_put_u32_le(nested_list + 8, 2u);
    SEC_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = nested_list, .size = sizeof(nested_list) },
        sec_dummy_submsg_cb, nullptr) == PROVEN_ERR_INVALID_FORMAT);

    /* M-03: sub_list != 0 in full header returns UNSUPPORTED; DISCONNECTING skips ACK */
    proven_net_conn_t pair[2];
    SEC_ASSERT(proven_net_pair(&pair[0], &pair[1]) == PROVEN_OK);
    rs_spice_channel_t ch = { 0 };
    ch.transport = proven_net_conn_transport(&pair[0]);
    ch.max_msg_bytes = 65536u;
    ch.ack_window = 1u;
    proven_transport_t peer = proven_net_conn_transport(&pair[1]);

    uint8_t disc_hdr[RS_SPICE_FULL_HEADER_SIZE] = { 0 };
    rs_put_u64_le(disc_hdr + 0, 1u);
    rs_put_u16_le(disc_hdr + 8, RS_SPICE_MSG_DISCONNECTING);
    rs_put_u32_le(disc_hdr + 10, 0u);
    rs_put_u32_le(disc_hdr + 14, 0u);
    proven_result_size_t wr = proven_transport_write(
        peer, (proven_mem_view_t){ .ptr = disc_hdr, .size = sizeof(disc_hdr) },
        proven_net_deadline_in(1000u));
    SEC_ASSERT(proven_is_ok(wr.err) && wr.value == sizeof(disc_hdr));

    rs_spice_msg_hdr_t rhdr = { 0 };
    proven_mem_t rbody = { 0 };
    proven_allocator_t alloc = proven_heap_allocator();
    SEC_ASSERT(rs_spice_channel_read_msg(
        &ch, alloc, proven_net_deadline_in(1000u), &rhdr, &rbody) == PROVEN_OK);
    SEC_ASSERT(rhdr.type == RS_SPICE_MSG_DISCONNECTING);

    uint8_t sink[8];
    proven_result_size_t ack_chk = proven_transport_read(
        peer, (proven_mem_mut_t){ .ptr = sink, .size = sizeof(sink) }, PROVEN_NET_DONT_WAIT);
    SEC_ASSERT(ack_chk.err == PROVEN_ERR_TIMEOUT);

    /* Full header with sub_list != 0 returns PROVEN_ERR_UNSUPPORTED */
    uint8_t sub_hdr[RS_SPICE_FULL_HEADER_SIZE] = { 0 };
    rs_put_u64_le(sub_hdr + 0, 2u);
    rs_put_u16_le(sub_hdr + 8, RS_SPICE_MSG_NOTIFY);
    rs_put_u32_le(sub_hdr + 10, 0u);
    rs_put_u32_le(sub_hdr + 14, 16u);
    wr = proven_transport_write(
        peer, (proven_mem_view_t){ .ptr = sub_hdr, .size = sizeof(sub_hdr) },
        proven_net_deadline_in(1000u));
    SEC_ASSERT(proven_is_ok(wr.err));
    SEC_ASSERT(rs_spice_channel_read_msg(
        &ch, alloc, proven_net_deadline_in(1000u), &rhdr, &rbody) == PROVEN_ERR_UNSUPPORTED);

    (void)proven_net_close(&pair[0]);
    (void)proven_net_close(&pair[1]);

    /* H-29: rs_spice_channel_dispatch_msg handles SET_ACK + PING + channel payload inside RS_SPICE_MSG_LIST */
    proven_net_conn_t dpair[2];
    SEC_ASSERT(proven_net_pair(&dpair[0], &dpair[1]) == PROVEN_OK);
    rs_spice_channel_t dch = { 0 };
    dch.transport = proven_net_conn_transport(&dpair[0]);
    dch.mini_header = true;
    dch.max_msg_bytes = 65536u;
    proven_transport_t dpeer = proven_net_conn_transport(&dpair[1]);

    uint8_t list_msg[2u + 12u + (6u + 8u) + (6u + 12u) + (6u + 4u)];
    memset(list_msg, 0, sizeof(list_msg));
    size_t lpos = 2u + 12u;
    rs_put_u16_le(list_msg + 0u, 3u);
    /* Sub 0: SET_ACK (gen=7, win=16) */
    rs_put_u32_le(list_msg + 2u, (uint32_t)lpos);
    rs_put_u16_le(list_msg + lpos + 0u, RS_SPICE_MSG_SET_ACK);
    rs_put_u32_le(list_msg + lpos + 2u, 8u);
    rs_put_u32_le(list_msg + lpos + 6u, 7u);
    rs_put_u32_le(list_msg + lpos + 10u, 16u);
    lpos += 14u;
    /* Sub 1: PING (id=0x11223344, ts=0x5566778899aabbcc) */
    rs_put_u32_le(list_msg + 6u, (uint32_t)lpos);
    rs_put_u16_le(list_msg + lpos + 0u, RS_SPICE_MSG_PING);
    rs_put_u32_le(list_msg + lpos + 2u, 12u);
    rs_put_u32_le(list_msg + lpos + 6u, 0x11223344u);
    rs_put_u64_le(list_msg + lpos + 10u, 0x5566778899aabbccULL);
    lpos += 18u;
    /* Sub 2: Channel payload (type=101, size=4, byte0=0x5a) */
    rs_put_u32_le(list_msg + 10u, (uint32_t)lpos);
    rs_put_u16_le(list_msg + lpos + 0u, 101u);
    rs_put_u32_le(list_msg + lpos + 2u, 4u);
    list_msg[lpos + 6u] = 0x5au;

    rs_spice_msg_hdr_t lhdr = { .type = RS_SPICE_MSG_LIST, .size = sizeof(list_msg) };
    sec_dispatch_cap_t dcap = { 0 };
    SEC_ASSERT(rs_spice_channel_dispatch_msg(
        &dch, &lhdr,
        (proven_mem_view_t){ .ptr = list_msg, .size = sizeof(list_msg) },
        proven_net_deadline_in(1000u), sec_capture_submsg_cb, &dcap) == PROVEN_OK);
    SEC_ASSERT(dcap.count == 1u && dcap.types[0] == 101u && dcap.sizes[0] == 4u && dcap.first_byte[0] == 0x5au);
    SEC_ASSERT(dch.ack_generation == 7u && dch.ack_window == 16u);

    /* Verify ACK_SYNC (6+4=10B) and PONG (6+12=18B) were both emitted on peer */
    uint8_t replies[28];
    size_t got_tot = 0u;
    while (got_tot < sizeof(replies)) {
        proven_result_size_t rr = proven_transport_read(
            dpeer, (proven_mem_mut_t){ .ptr = replies + got_tot, .size = sizeof(replies) - got_tot },
            proven_net_deadline_in(1000u));
        SEC_ASSERT(proven_is_ok(rr.err) && rr.value > 0u);
        got_tot += rr.value;
    }
    SEC_ASSERT(rs_get_u16_le(replies + 0u) == RS_SPICE_MSGC_ACK_SYNC);
    SEC_ASSERT(rs_get_u32_le(replies + 6u) == 7u);
    SEC_ASSERT(rs_get_u16_le(replies + 10u) == RS_SPICE_MSGC_PONG);
    SEC_ASSERT(rs_get_u32_le(replies + 16u) == 0x11223344u);

    (void)proven_net_close(&dpair[0]);
    (void)proven_net_close(&dpair[1]);
    return 0;
}

static int test_r2_display_hardening(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);

    uint8_t mcreate[20] = { 0 };
    rs_put_u32_le(mcreate + 0, 0u);
    rs_put_u32_le(mcreate + 4, 8u);
    rs_put_u32_le(mcreate + 8, 8u);
    rs_put_u32_le(mcreate + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(mcreate + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = mcreate, .size = sizeof(mcreate) }) == PROVEN_OK);

    /* L-06: Offscreen surface DRAW_FILL does not mark primary dirty */
    rs_put_u32_le(mcreate + 0, 1u);
    rs_put_u32_le(mcreate + 16, 0u); /* offscreen */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = mcreate, .size = sizeof(mcreate) }) == PROVEN_OK);
    rs_display_clear_dirty(&st);
    uint8_t mfill[64] = { 0 };
    rs_put_u32_le(mfill + 0, 1u);
    sec_put_rect(mfill + 4, 0, 0, 4, 4);
    mfill[20] = RS_SPICE_CLIP_NONE;
    mfill[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(mfill + 22, 0x00112233u);
    rs_put_u16_le(mfill + 26, RS_SPICE_ROPD_OP_PUT);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = mfill, .size = 41u }) == PROVEN_OK);
    SEC_ASSERT(!st.dirty_valid);

    /* M-12: src_bitmap_off == 0 rejected on COPY / ALPHA_BLEND / TRANSPARENT */
    uint8_t mcopy[64] = { 0 };
    rs_put_u32_le(mcopy + 0, 0u);
    sec_put_rect(mcopy + 4, 0, 0, 4, 4);
    mcopy[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(mcopy + 21, 0u); /* src_bitmap_off == 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = mcopy, .size = 57u }) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t malpha[64] = { 0 };
    sec_put_rect(malpha + 4, 0, 0, 4, 4);
    malpha[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(malpha + 23, 0u); /* src_bitmap_off == 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = malpha, .size = 43u }) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t mtrans[64] = { 0 };
    sec_put_rect(mtrans + 4, 0, 0, 4, 4);
    mtrans[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(mtrans + 21, 0u); /* src_bitmap_off == 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_TRANSPARENT,
        (proven_mem_view_t){ .ptr = mtrans, .size = 49u }) == PROVEN_ERR_INVALID_FORMAT);

    /* M-13 & M-20: STREAM_CREATE dedup + destroy hooks */
    sec_stream_cb_ctx_t sctx = { 0 };
    st.cb_ctx = &sctx;
    st.decode_jpeg_fn = sec_stub_jpeg_solid;
    st.stream_destroy_fn = sec_on_stream_destroy;
    st.stream_destroy_all_fn = sec_on_stream_destroy_all;

    uint8_t sc_msg[51] = { 0 };
    rs_put_u32_le(sc_msg + 0, 0u);
    rs_put_u32_le(sc_msg + 4, 77u);
    sc_msg[9] = RS_SPICE_VIDEO_CODEC_H264;
    rs_put_u32_le(sc_msg + 18, 64u);
    rs_put_u32_le(sc_msg + 22, 64u);
    sc_msg[50] = RS_SPICE_CLIP_NONE;
    for (unsigned rep = 0u; rep < RS_DISPLAY_MAX_STREAMS + 2u; ++rep) {
        SEC_ASSERT(rs_display_handle_msg(
            &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
            (proven_mem_view_t){ .ptr = sc_msg, .size = sizeof(sc_msg) }) == PROVEN_OK);
    }
    SEC_ASSERT(sctx.destroy_count == RS_DISPLAY_MAX_STREAMS + 1u);
    uint8_t sd_msg[4];
    rs_put_u32_le(sd_msg, 77u);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DESTROY,
        (proven_mem_view_t){ .ptr = sd_msg, .size = sizeof(sd_msg) }) == PROVEN_OK);
    SEC_ASSERT(sctx.destroy_count == RS_DISPLAY_MAX_STREAMS + 2u);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DESTROY_ALL,
        (proven_mem_view_t){ 0 }) == PROVEN_OK);
    SEC_ASSERT(sctx.destroy_all_count == 1u);

    /* Seed [0,0,2,2) on primary surface 0 with green 0x80 so premultiplied Over + alpha flip is observable */
    uint8_t bgfill[41] = { 0 };
    rs_put_u32_le(bgfill + 0, 0u);
    sec_put_rect(bgfill + 4, 0, 0, 2, 2);
    bgfill[20] = RS_SPICE_CLIP_NONE;
    bgfill[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(bgfill + 22, 0x00008000u);
    rs_put_u16_le(bgfill + 26, RS_SPICE_ROPD_OP_PUT);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = bgfill, .size = sizeof(bgfill) }) == PROVEN_OK);

    /* L-06/C-05/M-09: JPEG_ALPHA field order + 28-byte "  ZL" XXXA tail + premultiplied Over */
    uint8_t jalpha[128] = { 0 };
    rs_put_u32_le(jalpha + 0, 0u);
    sec_put_rect(jalpha + 4, 0, 0, 2, 2);
    jalpha[20] = RS_SPICE_CLIP_NONE;
    jalpha[21] = 0u;                  /* alpha_flags (flags8) */
    jalpha[22] = 255u;                /* global_alpha */
    rs_put_u32_le(jalpha + 23, 43u);  /* src_bitmap_off = 43 */
    sec_put_rect(jalpha + 27, 0, 0, 2, 2);
    uint8_t *desc = jalpha + 43u;
    rs_put_u64_le(desc + 0, 42u); /* id = 42 */
    desc[8] = RS_SPICE_IMAGE_TYPE_JPEG_ALPHA;
    desc[9] = RS_SPICE_IMAGE_FLAG_CACHE_ME;
    rs_put_u32_le(desc + 10, 2u);
    rs_put_u32_le(desc + 14, 2u);
    uint8_t *jp = desc + 18u;
    jp[0] = 0u; /* top_down = false -> alpha flipped */
    rs_put_u32_le(jp + 1, 2u); /* jpeg_size */
    rs_put_u32_le(jp + 5, 2u + 28u + 5u); /* data_size */
    jp[9] = 0xffu; jp[10] = 0xd8u; /* dummy jpeg bytes */
    uint8_t *lz_hdr = jp + 11u;
    rs_put_u32_le(lz_hdr + 0u, 0x4c5a2020u); /* "  ZL" */
    lz_hdr[4] = 0u; lz_hdr[5] = 1u; lz_hdr[6] = 0u; lz_hdr[7] = 1u; /* v1.1 BE */
    lz_hdr[11] = 10u; /* RS_LZ_TYPE_XXXA BE */
    lz_hdr[15] = 2u;  /* width=2 BE */
    lz_hdr[19] = 2u;  /* height=2 BE */
    lz_hdr[23] = 8u;  /* stride=8 BE */
    /* lz_top_down (bytes 24..27) = 0 */
    lz_hdr[28] = 3u; /* LZ literal 4 alpha bytes */
    lz_hdr[29] = 0x11u; lz_hdr[30] = 0x22u; lz_hdr[31] = 0x33u; lz_hdr[32] = 0x44u;
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha, .size = 43u + 18u + 9u + 2u + 28u + 5u }) == PROVEN_OK);

    /* Missing alpha tail on JPEG_ALPHA (data_size == jsize) must fail */
    uint8_t jalpha_no_tail[128];
    memcpy(jalpha_no_tail, jalpha, sizeof(jalpha));
    rs_put_u64_le(jalpha_no_tail + 43u, 43u);
    jalpha_no_tail[43u + 9u] = 0u;
    rs_put_u32_le(jalpha_no_tail + 43u + 18u + 5u, 2u);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha_no_tail, .size = 43u + 18u + 9u + 2u }) == PROVEN_ERR_INVALID_FORMAT);
    const rs_surface_t *prim = rs_display_primary(&st);
    SEC_ASSERT(prim != nullptr);
    /* Premultiplied Over on bg=0x80 with srcG=0x55: row0 a={0x33,0x44}->G={187,178}, row1 a={0x11,0x22}->G={204,195} */
    SEC_ASSERT(prim->pixels[1] == (uint8_t)(0x55u + (0x80u * (255u - 0x33u)) / 255u) &&
               prim->pixels[5] == (uint8_t)(0x55u + (0x80u * (255u - 0x44u)) / 255u));
    SEC_ASSERT(prim->pixels[(8u * 1u + 0u) * 4u + 1u] == (uint8_t)(0x55u + (0x80u * (255u - 0x11u)) / 255u) &&
               prim->pixels[(8u * 1u + 1u) * 4u + 1u] == (uint8_t)(0x55u + (0x80u * (255u - 0x22u)) / 255u));

    /* M-14: INVAL_LIST skips type != 1 and evicts type == 1 */
    uint8_t inv[2u + 9u] = { 0 };
    rs_put_u16_le(inv + 0, 1u);
    inv[2] = 2u; /* palette, NOT pixmap */
    rs_put_u64_le(inv + 3, 42u);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_INVAL_LIST,
        (proven_mem_view_t){ .ptr = inv, .size = sizeof(inv) }) == PROVEN_OK);

    /* Cache hit still works via FROM_CACHE */
    rs_put_u64_le(desc + 0, 42u);
    desc[8] = RS_SPICE_IMAGE_TYPE_FROM_CACHE;
    desc[9] = 0u;
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha, .size = 43u + 18u }) == PROVEN_OK);
    SEC_ASSERT(st.stats.img_cache_hits == 1u);

    inv[2] = 1u; /* pixmap */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_INVAL_LIST,
        (proven_mem_view_t){ .ptr = inv, .size = sizeof(inv) }) == PROVEN_OK);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha, .size = 43u + 18u }) == PROVEN_ERR_NOT_FOUND);

    rs_display_destroy(&st);
    SEC_ASSERT(sctx.destroy_all_count == 2u);
    return 0;
}

static int test_r2_vdagent_inputs_cursor(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* M-15: Mid-header split + back-to-back VDAgentMessage framing on raw Main stream + oversized reject */
    rs_vdagent_rx_t rx;
    rs_vdagent_rx_init(&rx, alloc, 4096u);
    uint8_t pkt1[10] = { 0 };
    rs_put_u32_le(pkt1 + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(pkt1 + 4, RS_VD_AGENT_CLIPBOARD);

    uint8_t pkt2[12 + 21] = { 0 };
    rs_put_u32_le(pkt2 + 6, 2u); /* size = 2 */
    pkt2[10] = 0xBBu;
    pkt2[11] = 0xCCu;
    /* Back-to-back complete 21B message (type=CLIPBOARD_GRAB, size=1, payload=0xAA) */
    rs_put_u32_le(pkt2 + 12 + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(pkt2 + 12 + 4, RS_VD_AGENT_CLIPBOARD_GRAB);
    rs_put_u64_le(pkt2 + 12 + 8, 0u);
    rs_put_u32_le(pkt2 + 12 + 16, 1u);
    pkt2[12 + 20] = 0xAAu;

    sec_vd_cb_ctx_t vdctx = { 0 };
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = pkt1, .size = sizeof(pkt1) },
        sec_on_vd_msg, &vdctx) == PROVEN_OK);
    SEC_ASSERT(vdctx.count == 0u);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = pkt2, .size = sizeof(pkt2) },
        sec_on_vd_msg, &vdctx) == PROVEN_OK);
    SEC_ASSERT(vdctx.count == 2u);
    SEC_ASSERT(vdctx.types[0] == RS_VD_AGENT_CLIPBOARD && vdctx.sizes[0] == 2u && vdctx.first_byte[0] == 0xBBu);
    SEC_ASSERT(vdctx.types[1] == RS_VD_AGENT_CLIPBOARD_GRAB && vdctx.sizes[1] == 1u && vdctx.first_byte[1] == 0xAAu);

    uint8_t big_msg[RS_VD_AGENT_MSG_HDR_SIZE + 4097u];
    memset(big_msg, 0x11, sizeof(big_msg));
    rs_put_u32_le(big_msg + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(big_msg + 4, RS_VD_AGENT_CLIPBOARD);
    rs_put_u64_le(big_msg + 8, 0u);
    rs_put_u32_le(big_msg + 16, 4097u); /* > max_msg_bytes (4096) */
    /* Embed a forged inner FILE_XFER_START inside the oversized payload */
    rs_put_u32_le(big_msg + RS_VD_AGENT_MSG_HDR_SIZE + 0u, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(big_msg + RS_VD_AGENT_MSG_HDR_SIZE + 4u, RS_VD_AGENT_FILE_XFER_START);
    rs_put_u64_le(big_msg + RS_VD_AGENT_MSG_HDR_SIZE + 8u, 0u);
    rs_put_u32_le(big_msg + RS_VD_AGENT_MSG_HDR_SIZE + 16u, 0u);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = big_msg, .size = sizeof(big_msg) },
        sec_on_vd_msg, &vdctx) == PROVEN_ERR_OVERFLOW);
    SEC_ASSERT(!rx.stream.in_msg && rx.stream.skip_remaining == 0u && vdctx.count == 2u);

    uint8_t z_msg[RS_VD_AGENT_MSG_HDR_SIZE] = { 0 };
    rs_put_u32_le(z_msg + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(z_msg + 4, RS_VD_AGENT_CLIPBOARD_RELEASE);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = z_msg, .size = sizeof(z_msg) },
        sec_on_vd_msg, &vdctx) == PROVEN_OK);
    SEC_ASSERT(vdctx.count == 3u && vdctx.types[2] == RS_VD_AGENT_CLIPBOARD_RELEASE && vdctx.sizes[2] == 0u);

    /* H-13: invalid protocol latches corrupt until rx_reset */
    uint8_t bad_proto[RS_VD_AGENT_MSG_HDR_SIZE] = { 0 };
    rs_put_u32_le(bad_proto + 0, 99u);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = bad_proto, .size = sizeof(bad_proto) },
        sec_on_vd_msg, &vdctx) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(rx.stream.corrupt);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = z_msg, .size = sizeof(z_msg) },
        sec_on_vd_msg, &vdctx) == PROVEN_ERR_INVALID_FORMAT);
    rs_vdagent_rx_reset(&rx);
    SEC_ASSERT(!rx.stream.corrupt);
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = z_msg, .size = sizeof(z_msg) },
        sec_on_vd_msg, &vdctx) == PROVEN_OK);
    SEC_ASSERT(vdctx.count == 4u);
    rs_vdagent_rx_destroy(&rx);

    /* M-15: parse_clipboard_grab overflow -> PROVEN_ERR_OUT_OF_BOUNDS with full count */
    uint8_t grab_raw[16];
    grab_raw[0] = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    rs_put_u32_le(grab_raw + 4, 1u);
    rs_put_u32_le(grab_raw + 8, 2u);
    rs_put_u32_le(grab_raw + 12, 3u);
    uint32_t gtypes[2] = { 0 };
    size_t gnum = 0u;
    SEC_ASSERT(rs_vdagent_parse_clipboard_grab(
        true, (proven_mem_view_t){ .ptr = grab_raw, .size = sizeof(grab_raw) },
        nullptr, gtypes, 2u, &gnum) == PROVEN_ERR_OUT_OF_BOUNDS);
    SEC_ASSERT(gnum == 3u && gtypes[0] == 1u && gtypes[1] == 2u);

    /* L-07: monitors_config length check + file_xfer trailing [other] section */
    uint8_t mon2[28] = { 0 };
    rs_put_u32_le(mon2, 2u);
    SEC_ASSERT(rs_vdagent_parse_monitors_config(
        (proven_mem_view_t){ .ptr = mon2, .size = sizeof(mon2) },
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == PROVEN_ERR_INVALID_FORMAT);

    const char fx_other[] = "\x05\x00\x00\x00[vdagent-file-xfer]\nname=ok.txt\nsize=7\n[other]\nname=evil.exe\n";
    uint32_t fid = 0u;
    char fname[64] = { 0 };
    uint64_t fsz = 0u;
    SEC_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = (const uint8_t *)fx_other, .size = sizeof(fx_other) - 1u },
        &fid, fname, sizeof(fname), &fsz) == PROVEN_OK);
    SEC_ASSERT(fid == 5u && strcmp(fname, "ok.txt") == 0 && fsz == 7u);

    /* M-16 & L-05: Extreme rect coordinates under UBSan + VK_PAUSE + SIDE/EXTRA + partial drain */
    rs_rect_i32_t fr = rs_compute_fit_rect(INT32_MIN, INT32_MIN, 100u, 100u, 10);
    SEC_ASSERT(fr.right == 0 && fr.bottom == 0);
    rs_rect_i32_t huge_fit = { INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX };
    uint32_t gx = 0u, gy = 0u;
    SEC_ASSERT(rs_map_client_to_guest(0, 0, huge_fit, 1920u, 1080u, &gx, &gy));
    rs_viewport_layout_t hvp = { .dst_rect = huge_fit, .src_rect = { 0, 0, 1920, 1080 } };
    SEC_ASSERT(rs_map_client_to_guest_viewport(0, 0, &hvp, 1920u, 1080u, &gx, &gy));

    SEC_ASSERT(rs_win_llhook_to_xt_scancode(0x13u, 0u, false) == 0x451de1u);
    SEC_ASSERT(rs_xt_make_to_break(0x451de1u) == 0xc59de1u);

    rs_input_tracker_t trk;
    rs_input_tracker_init(&trk);
    rs_input_tracker_on_key(&trk, 0x1eu, true);
    rs_input_tracker_on_key(&trk, 0x451de1u, true);
    rs_input_tracker_on_mouse_button(&trk, RS_SPICE_MOUSE_BUTTON_SIDE, true);
    rs_input_tracker_on_mouse_button(&trk, RS_SPICE_MOUSE_BUTTON_EXTRA, true);
    uint32_t sc1[1] = { 0 };
    uint32_t bmask = 0u;
    SEC_ASSERT(rs_input_tracker_drain(&trk, sc1, 1u, &bmask) == 1u);
    SEC_ASSERT(sc1[0] == 0x1eu);
    SEC_ASSERT((bmask & RS_SPICE_MOUSE_BUTTON_MASK_SIDE) != 0u);
    SEC_ASSERT((bmask & RS_SPICE_MOUSE_BUTTON_MASK_EXTRA) != 0u);
    uint32_t sc2[2] = { 0 };
    SEC_ASSERT(rs_input_tracker_drain(&trk, sc2, 2u, &bmask) == 1u);
    SEC_ASSERT(sc2[0] == 0x451de1u && bmask == 0u);

    /* H-15: CURSOR_SET hot_x >= w clamps cleanly; invalid w=0 leaves st->x/y/visible unchanged */
    rs_cursor_state_t cst;
    rs_cursor_init(&cst, alloc);
    uint8_t clamp_cur[24 + 16] = { 0 };
    rs_put_u16_le(clamp_cur + 0, 10u);
    rs_put_u16_le(clamp_cur + 2, 20u);
    clamp_cur[4] = 1u;
    rs_put_u16_le(clamp_cur + 5, 0u);
    clamp_cur[15] = RS_SPICE_CURSOR_TYPE_ALPHA;
    rs_put_u16_le(clamp_cur + 16, 2u); /* w = 2 */
    rs_put_u16_le(clamp_cur + 18, 2u); /* h = 2 */
    rs_put_u16_le(clamp_cur + 20, 9u); /* hot_x = 9 >= w -> clamped to 1 */
    rs_put_u16_le(clamp_cur + 22, 5u); /* hot_y = 5 >= h -> clamped to 1 */
    SEC_ASSERT(rs_cursor_handle_msg(
        &cst, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = clamp_cur, .size = sizeof(clamp_cur) }) == PROVEN_OK);
    SEC_ASSERT(cst.current.hot_x == 1u && cst.current.hot_y == 1u);

    cst.x = 123;
    cst.y = 456;
    cst.visible = false;
    uint8_t bad_cur[24] = { 0 };
    rs_put_u16_le(bad_cur + 0, 99u);
    rs_put_u16_le(bad_cur + 2, 88u);
    bad_cur[4] = 1u;
    rs_put_u16_le(bad_cur + 5, 0u);
    bad_cur[15] = RS_SPICE_CURSOR_TYPE_ALPHA;
    rs_put_u16_le(bad_cur + 16, 0u); /* invalid w = 0 */
    rs_put_u16_le(bad_cur + 18, 2u);
    SEC_ASSERT(rs_cursor_handle_msg(
        &cst, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = bad_cur, .size = sizeof(bad_cur) }) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(cst.x == 123 && cst.y == 456 && !cst.visible);
    rs_cursor_destroy(&cst);

    /* M-24: COM1/2/3 superscript reserved names, strict UTF-8, GKeyFile unescape, duplicate/bad size */
    char sname[260] = { 0 };
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        PROVEN_LIT("COM\xc2\xb9.txt"), sname, sizeof(sname)) == PROVEN_ERR_INVALID_ARG);
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        PROVEN_LIT("lpt\xc2\xb2.dat"), sname, sizeof(sname)) == PROVEN_ERR_INVALID_ARG);
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        PROVEN_LIT("com\xc2\xb3"), sname, sizeof(sname)) == PROVEN_ERR_INVALID_ARG);

    static const uint8_t bad_utf8[] = { 'a', 0xC0u, 0xAFu, 0xEDu, 0xA0u, 0x80u, 'b' };
    SEC_ASSERT(rs_vdagent_sanitize_filename(
        (proven_u8str_view_t){ .ptr = bad_utf8, .size = sizeof(bad_utf8) },
        sname, sizeof(sname)) == PROVEN_OK);
    SEC_ASSERT(strcmp(sname, "a_____b") == 0);

    static const char fx_gkey[] =
        "\x09\x00\x00\x00[vdagent-file-xfer]\nname=my\\sfile\\sname.txt\nsize=42\n";
    SEC_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = (const uint8_t *)fx_gkey, .size = sizeof(fx_gkey) - 1u },
        &fid, fname, sizeof(fname), &fsz) == PROVEN_OK);
    SEC_ASSERT(fid == 9u && strcmp(fname, "my file name.txt") == 0 && fsz == 42u);

    static const char fx_dup_sz[] =
        "\x0a\x00\x00\x00[vdagent-file-xfer]\nname=a.txt\nsize=10\nsize=bogus\n";
    SEC_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = (const uint8_t *)fx_dup_sz, .size = sizeof(fx_dup_sz) - 1u },
        &fid, fname, sizeof(fname), &fsz) == PROVEN_ERR_INVALID_FORMAT);

    static const char fx_bad_sz[] =
        "\x0b\x00\x00\x00[vdagent-file-xfer]\nname=a.txt\nsize=12abc\n";
    SEC_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = (const uint8_t *)fx_bad_sz, .size = sizeof(fx_bad_sz) - 1u },
        &fid, fname, sizeof(fname), &fsz) == PROVEN_ERR_INVALID_FORMAT);
    return 0;
}

/* R3.9: the toolbar handle's switch, edge and place survive a save, and bad values are bounded. */
static int test_toolbar_handle_settings(void) {
    rs_global_settings_t gs;
    rs_settings_defaults(&gs);
    SEC_ASSERT(gs.toolbar_handle && gs.toolbar_handle_edge == RS_TB_EDGE_TOP && gs.toolbar_handle_pos == 500u);
    SEC_ASSERT(!gs.keep_aspect && !gs.monitors_one_window);
    proven_allocator_t a = proven_heap_allocator();
    static const char *const edges[] = { "top", "right", "bottom", "left" };
    for (int e = 0; e < (int)RS_TB_EDGE_COUNT; ++e) {
        rs_profile_list_t pl;
        rs_profile_list_init(&pl);
        rs_settings_defaults(&gs);
        gs.toolbar_handle = (e % 2) == 0;
        gs.toolbar_handle_edge = (rs_tb_edge_t)e;
        gs.toolbar_handle_pos = (uint32_t)(e * 333);
        gs.keep_aspect = (e % 2) == 1;   /* Fit menu, Keep Aspect Ratio */
        gs.monitors_one_window = e >= 2;  /* Res., Monitor windows */
        proven_u8str_t text = { 0 };
        SEC_ASSERT(rs_config_format(&pl, &gs, a, &text) == PROVEN_OK);
        char want[64];
        snprintf(want, sizeof want, "toolbar_handle_edge=%s\n", edges[e]);
        SEC_ASSERT(proven_u8str_view_find(proven_u8str_as_view(&text), 0u, proven_u8str_view_from_cstr(want)) != PROVEN_INDEX_NOT_FOUND);
        rs_global_settings_t back;
        rs_settings_defaults(&back);
        SEC_ASSERT(rs_config_parse(&pl, &back, proven_u8str_as_view(&text)) == PROVEN_OK);
        SEC_ASSERT(back.toolbar_handle == gs.toolbar_handle && back.toolbar_handle_edge == gs.toolbar_handle_edge &&
                   back.toolbar_handle_pos == gs.toolbar_handle_pos && back.keep_aspect == gs.keep_aspect &&
                   back.monitors_one_window == gs.monitors_one_window);
        proven_u8str_destroy(a, &text);
    }
    static const char ini_bad[] = "[settings]\ntoolbar_handle=off\ntoolbar_handle_edge=middle\ntoolbar_handle_pos=4000\n";
    rs_profile_list_t pl;
    rs_profile_list_init(&pl);
    rs_settings_defaults(&gs);
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){ .ptr = (const uint8_t *)ini_bad, .size = sizeof(ini_bad) - 1u }) == PROVEN_OK);
    SEC_ASSERT(!gs.toolbar_handle && gs.toolbar_handle_edge == RS_TB_EDGE_TOP && gs.toolbar_handle_pos == RS_TB_HANDLE_POS_MAX);
    gs.toolbar_handle_edge = (rs_tb_edge_t)9;
    gs.toolbar_handle_pos = 70000u;
    rs_settings_normalize(&gs);
    SEC_ASSERT(gs.toolbar_handle_edge == RS_TB_EDGE_TOP && gs.toolbar_handle_pos == RS_TB_HANDLE_POS_MAX);
    return 0;
}

static int test_r3_ini_and_config_hardening(void) {
    /* M-04: omitted tls defaults to true; strict bool tokens; malformed rejected */
    rs_profile_list_t pl;
    rs_global_settings_t gs;
    rs_profile_list_init(&pl);
    rs_settings_defaults(&gs);

    static const char ini_ok[] =
        "[settings]\n"
        "default_tls=off\n"
        "toolbar_pinned=yes\n"
        "download_dir=/tmp/dl\n"
        "[p_default]\n"
        "host=10.0.0.1\n"
        "port=5900\n"
        "[p_yes]\n"
        "host=10.0.0.2\n"
        "port=5901\n"
        "tls=yes\n"
        "[p_off]\n"
        "host=10.0.0.3\n"
        "port=5902\n"
        "tls=off\n";
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_ok, .size = sizeof(ini_ok) - 1u
    }) == PROVEN_OK);
    SEC_ASSERT(!gs.default_tls);
    SEC_ASSERT(gs.toolbar_pinned);
    SEC_ASSERT(strcmp(gs.download_dir, "/tmp/dl") == 0);
    SEC_ASSERT(pl.count == 3u);
    SEC_ASSERT(pl.items[0].use_tls);
    SEC_ASSERT(pl.items[1].use_tls);
    SEC_ASSERT(!pl.items[2].use_tls);

    static const char ini_bad_tls[] =
        "[p1]\n"
        "host=10.0.0.1\n"
        "port=5900\n"
        "tls=maybe\n";
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_bad_tls, .size = sizeof(ini_bad_tls) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    static const char ini_setting_nonkv[] =
        "[settings]\n"
        "not_a_kv_line\n";
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_setting_nonkv, .size = sizeof(ini_setting_nonkv) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    static const char ini_setting_unknown_bool[] =
        "[settings]\n"
        "default_tls=maybe\n";
    rs_profile_list_t pl_tmp;
    rs_global_settings_t gs_tmp;
    rs_profile_list_init(&pl_tmp);
    rs_settings_defaults(&gs_tmp);
    SEC_ASSERT(rs_config_parse(&pl_tmp, &gs_tmp, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_setting_unknown_bool, .size = sizeof(ini_setting_unknown_bool) - 1u
    }) == PROVEN_OK);
    SEC_ASSERT(gs_tmp.default_tls);

    /* M-05: reserved section name & invalid chars */
    rs_profile_t badp = { .host = "example.com", .port = 5900u, .use_tls = true };
    snprintf(badp.name, sizeof(badp.name), "%s", "settings");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);
    snprintf(badp.name, sizeof(badp.name), "%s", "Settings");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);
    snprintf(badp.name, sizeof(badp.name), "%s", " lead");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);
    snprintf(badp.name, sizeof(badp.name), "%s", "trail ");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);
    snprintf(badp.name, sizeof(badp.name), "%s", "tab\tname");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);
    snprintf(badp.name, sizeof(badp.name), "%s", "del\x7fname");
    SEC_ASSERT(rs_profile_validate(&badp) == PROVEN_ERR_INVALID_ARG);

    /* M-06: embedded NUL and invalid {nullptr, >0} view */
    const char nul_ini[24] = "[a]\nhost=x\0y\nport=5900\n";
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)nul_ini, .size = sizeof(nul_ini)
    }) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = nullptr, .size = 4u
    }) == PROVEN_ERR_INVALID_ARG);
    SEC_ASSERT(rs_profiles_parse(&pl, (proven_u8str_view_t){
        .ptr = nullptr, .size = 4u
    }) == PROVEN_ERR_INVALID_ARG);

    /* M-07: download_dir bounds and control chars */
    char long_dl[32 + RS_PROFILE_CA_CAP + 8];
    int n_pre = snprintf(long_dl, sizeof(long_dl), "[settings]\ndownload_dir=");
    SEC_ASSERT(n_pre > 0);
    memset(long_dl + n_pre, 'a', RS_PROFILE_CA_CAP);
    long_dl[n_pre + RS_PROFILE_CA_CAP] = '\n';
    long_dl[n_pre + RS_PROFILE_CA_CAP + 1] = '\0';
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)long_dl, .size = (size_t)(n_pre + RS_PROFILE_CA_CAP + 1)
    }) == PROVEN_ERR_OUT_OF_BOUNDS);

    static const char ini_del_dl[] = "[settings]\ndownload_dir=/tmp/bad\x7f" "dir\n";
    SEC_ASSERT(rs_config_parse(&pl, &gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_del_dl, .size = sizeof(ini_del_dl) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    /* M-08: corrupt count > RS_MAX_PROFILES guarded */
    rs_profile_list_t cor;
    rs_profile_list_init(&cor);
    cor.count = RS_MAX_PROFILES + 1u;
    rs_profile_t vp = { .name = "good", .host = "127.0.0.1", .port = 5900u, .use_tls = true };
    proven_u8str_view_t good_v = { .ptr = (const uint8_t *)"good", .size = 4u };
    SEC_ASSERT(rs_profile_list_add_or_update(&cor, &vp) == PROVEN_ERR_INVALID_STATE);
    SEC_ASSERT(rs_profile_list_remove(&cor, good_v) == PROVEN_ERR_INVALID_STATE);
    SEC_ASSERT(rs_profile_list_find(&cor, good_v) == nullptr);
    proven_u8str_t tmp_out = { 0 };
    SEC_ASSERT(rs_profiles_format(&cor, proven_heap_allocator(), &tmp_out) == PROVEN_ERR_INVALID_STATE);

    /* L-03: atomic config parse failure leaves caller structs untouched */
    rs_profile_list_t prev_pl;
    rs_global_settings_t prev_gs;
    rs_profile_list_init(&prev_pl);
    rs_settings_defaults(&prev_gs);
    SEC_ASSERT(rs_profile_list_add_or_update(&prev_pl, &vp) == PROVEN_OK);
    prev_gs.default_tls = false;
    prev_gs.forced_width = 1600u;

    static const char ini_partial_fail[] =
        "[settings]\n"
        "default_tls=true\n"
        "forced_width=1920\n"
        "[new_ok]\n"
        "host=10.1.1.1\n"
        "port=5900\n"
        "[new_bad]\n"
        "host=10.1.1.2\n"
        "port=5901\n"
        "tls=bogus\n";
    SEC_ASSERT(rs_config_parse(&prev_pl, &prev_gs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_partial_fail, .size = sizeof(ini_partial_fail) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(prev_pl.count == 1u);
    SEC_ASSERT(strcmp(prev_pl.items[0].name, "good") == 0);
    SEC_ASSERT(!prev_gs.default_tls);
    SEC_ASSERT(prev_gs.forced_width == 1600u);

    /* Batch 5 M-36: BOM strip, empty key rejection, CI profile keys, forced_width overflow, ca_path space check */
    static const char ini_bom_ci[] =
        "\xEF\xBB\xBF"
        "[settings]\n"
        "download_dir=  /tmp/clean  \n"
        "[CIProf]\n"
        "HOST=10.0.0.9\n"
        "PORT=5910\n"
        "TLS=off\n"
        "CA_PATH=/etc/ca.pem\n";
    rs_profile_list_t bpl;
    rs_global_settings_t bgs;
    rs_profile_list_init(&bpl);
    rs_settings_defaults(&bgs);
    SEC_ASSERT(rs_config_parse(&bpl, &bgs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_bom_ci, .size = sizeof(ini_bom_ci) - 1u
    }) == PROVEN_OK);
    SEC_ASSERT(strcmp(bgs.download_dir, "/tmp/clean") == 0);
    SEC_ASSERT(bpl.count == 1u && strcmp(bpl.items[0].host, "10.0.0.9") == 0);
    SEC_ASSERT(bpl.items[0].port == 5910u && !bpl.items[0].use_tls);
    SEC_ASSERT(strcmp(bpl.items[0].ca_path, "/etc/ca.pem") == 0);

    static const char ini_empty_key1[] = "[settings]\n=1\n";
    SEC_ASSERT(rs_config_parse(&bpl, &bgs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_empty_key1, .size = sizeof(ini_empty_key1) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    static const char ini_empty_key2[] = "[p]\nhost=10.0.0.1\nport=5900\n=bad\n";
    SEC_ASSERT(rs_config_parse(&bpl, &bgs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_empty_key2, .size = sizeof(ini_empty_key2) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    static const char ini_fw_ovf[] = "[settings]\nforced_width=99999999999999999999\n";
    SEC_ASSERT(rs_config_parse(&bpl, &bgs, (proven_u8str_view_t){
        .ptr = (const uint8_t *)ini_fw_ovf, .size = sizeof(ini_fw_ovf) - 1u
    }) == PROVEN_ERR_INVALID_FORMAT);

    rs_profile_t space_ca = { .name = "ok", .host = "10.0.0.1", .port = 5900u, .use_tls = true };
    snprintf(space_ca.ca_path, sizeof(space_ca.ca_path), " /etc/ca.pem");
    SEC_ASSERT(rs_profile_validate(&space_ca) == PROVEN_ERR_INVALID_ARG);
    snprintf(space_ca.ca_path, sizeof(space_ca.ca_path), "/etc/ca.pem ");
    SEC_ASSERT(rs_profile_validate(&space_ca) == PROVEN_ERR_INVALID_ARG);

    return 0;
}

static size_t sec_build_link_reply(
    uint8_t *out,
    uint32_t minor,
    uint32_t err_code,
    uint32_t common_caps) {
    rs_put_u32_le(out + 0, RS_SPICE_MAGIC);
    rs_put_u32_le(out + 4, RS_SPICE_VERSION_MAJOR);
    rs_put_u32_le(out + 8, minor);
    rs_put_u32_le(out + 12, 186u);
    uint8_t *b = out + 16;
    rs_put_u32_le(b + 0, err_code);
    memset(b + 4, 0, RS_SPICE_TICKET_PUBKEY_BYTES);
    rs_put_u32_le(b + 166, 1u);
    rs_put_u32_le(b + 170, 1u);
    rs_put_u32_le(b + 174, 178u);
    rs_put_u32_le(b + 178, common_caps);
    rs_put_u32_le(b + 182, 0u);
    return 202u;
}

typedef struct {
    uint8_t buf[512];
    size_t  len;
    size_t  pos;
} sec_mem_t;

static proven_result_size_t sec_mem_read(
    void *ctx,
    proven_mem_mut_t dst,
    proven_net_deadline_t until) {
    (void)until;
    sec_mem_t *m = (sec_mem_t *)ctx;
    if (m->pos >= m->len) return (proven_result_size_t){ .err = PROVEN_ERR_EOF, .value = 0u };
    size_t n = m->len - m->pos;
    if (n > dst.size) n = dst.size;
    memcpy(dst.ptr, m->buf + m->pos, n);
    m->pos += n;
    return (proven_result_size_t){ .err = PROVEN_OK, .value = n };
}

static proven_result_size_t sec_mem_write(
    void *ctx,
    proven_mem_view_t src,
    proven_net_deadline_t until) {
    (void)ctx;
    (void)until;
    return (proven_result_size_t){ .err = PROVEN_OK, .value = src.size };
}

static int test_batch2_link_and_conn_hardening(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* M-03: sub_list != 0 rejected BEFORE max_msg_bytes/alloc check; L-03: invalid alloc checked pre-read */
    {
        proven_net_conn_t pair[2];
        SEC_ASSERT(proven_net_pair(&pair[0], &pair[1]) == PROVEN_OK);
        rs_spice_channel_t ch = { 0 };
        ch.transport = proven_net_conn_transport(&pair[0]);
        ch.max_msg_bytes = 65536u;
        proven_transport_t peer = proven_net_conn_transport(&pair[1]);

        uint8_t big_sub_hdr[RS_SPICE_FULL_HEADER_SIZE] = { 0 };
        rs_put_u64_le(big_sub_hdr + 0, 1u);
        rs_put_u16_le(big_sub_hdr + 8, RS_SPICE_MSG_NOTIFY);
        rs_put_u32_le(big_sub_hdr + 10, 64u * 1024u * 1024u); /* > ch.max_msg_bytes */
        rs_put_u32_le(big_sub_hdr + 14, 12u);                 /* sub_list != 0 */
        proven_result_size_t wr = proven_transport_write(
            peer, (proven_mem_view_t){ .ptr = big_sub_hdr, .size = sizeof(big_sub_hdr) },
            proven_net_deadline_in(1000u));
        SEC_ASSERT(proven_is_ok(wr.err));

        rs_spice_msg_hdr_t hdr = { 0 };
        proven_mem_t body = { 0 };
        /* Invalid allocator rejected before reading header bytes from wire */
        proven_allocator_t bad_alloc = { 0 };
        SEC_ASSERT(rs_spice_channel_read_msg(
            &ch, bad_alloc, proven_net_deadline_in(1000u), &hdr, &body) == PROVEN_ERR_INVALID_ARG);
        /* Next read sees the untouched header and rejects sub_list != 0 as UNSUPPORTED (not OVERFLOW) */
        SEC_ASSERT(rs_spice_channel_read_msg(
            &ch, alloc, proven_net_deadline_in(1000u), &hdr, &body) == PROVEN_ERR_UNSUPPORTED);

        (void)proven_net_close(&pair[0]);
        (void)proven_net_close(&pair[1]);
    }

    /* M-04 & L-02 & L-03: channel-type default max_msg_bytes, minor >= 2, embedded NUL */
    {
        uint32_t spice_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) |
                              (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE);
        uint8_t reply_frame[202];
        SEC_ASSERT(sec_build_link_reply(reply_frame, RS_SPICE_VERSION_MINOR + 1u, RS_SPICE_LINK_ERR_OK, spice_caps) == 202u);
        rs_spice_link_reply_t rep = { 0 };
        SEC_ASSERT(rs_spice_link_decode_reply(
            (proven_mem_view_t){ .ptr = reply_frame, .size = sizeof(reply_frame) }, &rep) == PROVEN_OK);

        SEC_ASSERT(sec_build_link_reply(reply_frame, RS_SPICE_VERSION_MINOR - 1u, RS_SPICE_LINK_ERR_OK, spice_caps) == 202u);
        SEC_ASSERT(rs_spice_link_decode_reply(
            (proven_mem_view_t){ .ptr = reply_frame, .size = sizeof(reply_frame) }, &rep) == PROVEN_ERR_UNSUPPORTED);

        const struct {
            uint8_t ch_type;
            size_t  expected_max;
        } cases[] = {
            { RS_SPICE_CH_DISPLAY, 64u * 1024u * 1024u },
            { RS_SPICE_CH_MAIN,     4u * 1024u * 1024u },
            { RS_SPICE_CH_INPUTS,   1u * 1024u * 1024u },
        };
        for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            sec_mem_t m = { 0 };
            size_t n = sec_build_link_reply(m.buf, RS_SPICE_VERSION_MINOR + 1u, RS_SPICE_LINK_ERR_OK, 0u);
            /* Fail cleanly after reply before RSA (need_secured) just after defaults are applied?
             * No: inject a tiny valid RSA-1024 e=3 SPKI in pub_key + auth_res=OK! */
            static const uint8_t rsa_prefix[] = {
                0x30, 0x81, 0x9d, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7,
                0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x81, 0x8b, 0x00, 0x30, 0x81,
                0x87, 0x02, 0x81, 0x81, 0x00,
            };
            uint8_t *pk = m.buf + 20u;
            memset(pk, 0, RS_SPICE_TICKET_PUBKEY_BYTES);
            memcpy(pk, rsa_prefix, sizeof(rsa_prefix));
            pk[sizeof(rsa_prefix)] = 0x80u;
            pk[sizeof(rsa_prefix) + 127u] = 0x01u;
            pk[sizeof(rsa_prefix) + 128u] = 0x02u;
            pk[sizeof(rsa_prefix) + 129u] = 0x01u;
            pk[sizeof(rsa_prefix) + 130u] = 0x03u; /* e = 3 -> 160 bytes + 2 trailing zero bytes */
            rs_put_u32_le(m.buf + n, RS_SPICE_LINK_ERR_OK);
            m.len = n + 4u;

            proven_transport_t t = { .ctx = &m, .read_fn = sec_mem_read, .write_fn = sec_mem_write };
            rs_spice_channel_t ch = { 0 };
            rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
            rs_spice_handshake_opts_t hs = {
                .password = PROVEN_LIT("pw"),
                .channel_type = cases[i].ch_type,
            };
            SEC_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_OK);
            SEC_ASSERT(ch.max_msg_bytes == cases[i].expected_max);
            rs_spice_channel_close(&ch);
        }

        /* L-01: RSA-1024 SPKI with e=3 (160B + 2B trailing 0x00) parses; non-zero trailing byte fails */
        {
            uint8_t spki[RS_SPICE_TICKET_PUBKEY_BYTES] = { 0 };
            static const uint8_t hdr[] = {
                0x30, 0x81, 0x9d, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7,
                0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x81, 0x8b, 0x00, 0x30, 0x81,
                0x87, 0x02, 0x81, 0x81, 0x00,
            };
            memcpy(spki, hdr, sizeof(hdr));
            spki[sizeof(hdr)] = 0x80u;
            spki[sizeof(hdr) + 127u] = 0x01u;
            spki[sizeof(hdr) + 128u] = 0x02u;
            spki[sizeof(hdr) + 129u] = 0x01u;
            spki[sizeof(hdr) + 130u] = 0x03u;
            uint8_t n_out[RS_RSA1024_BYTES];
            uint8_t e_out[8];
            size_t e_len = 0u;
            SEC_ASSERT(rs_rsa1024_parse_spki(
                (proven_mem_view_t){ .ptr = spki, .size = sizeof(spki) },
                n_out, e_out, &e_len) == PROVEN_OK);
            SEC_ASSERT(e_len == 1u && e_out[0] == 3u);

            spki[RS_SPICE_TICKET_PUBKEY_BYTES - 1u] = 0x01u;
            SEC_ASSERT(rs_rsa1024_parse_spki(
                (proven_mem_view_t){ .ptr = spki, .size = sizeof(spki) },
                n_out, e_out, &e_len) == PROVEN_ERR_INVALID_FORMAT);
        }

        /* L-02: embedded NUL in password / host rejected */
        {
            sec_mem_t m = { 0 };
            proven_transport_t t = { .ctx = &m, .read_fn = sec_mem_read, .write_fn = sec_mem_write };
            rs_spice_channel_t ch = { 0 };
            rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
            static const uint8_t nul_pw[4] = { 'a', 'b', 0, 'c' };
            rs_spice_handshake_opts_t hs = {
                .password = { .ptr = nul_pw, .size = sizeof(nul_pw) },
                .channel_type = RS_SPICE_CH_MAIN,
            };
            SEC_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);

            static const uint8_t nul_host[4] = { 'h', 0, 'o', 's' };
            hs.password = PROVEN_LIT("ok");
            hs.host = (proven_u8str_view_t){ .ptr = nul_host, .size = sizeof(nul_host) };
            SEC_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);
        }
    }

    return 0;
}

/* ini-preserve (R3.14, T033): what this version cannot read survives a save. */
static bool sec_view_has(proven_u8str_view_t hay, const char *needle) {
    size_t n = strlen(needle);
    if (n == 0u || hay.size < n) return n == 0u;
    for (size_t i = 0u; i + n <= hay.size; ++i) {
        if (memcmp(hay.ptr + i, needle, n) == 0) return true;
    }
    return false;
}

static bool sec_u8eq(const proven_u8str_t *x, const proven_u8str_t *y) {
    proven_u8str_view_t a = proven_u8str_as_view(x), b = proven_u8str_as_view(y);
    return a.size == b.size && (a.size == 0u || memcmp(a.ptr, b.ptr, a.size) == 0);
}

static proven_u8str_view_t sec_cview(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const uint8_t *)s, .size = strlen(s) };
}

/* Loads `text` like the app does and writes it back with `edit` applied (nullptr: no change). */
typedef void (*sec_ini_edit_fn)(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep);

static proven_err_t sec_ini_save(proven_u8str_view_t text, sec_ini_edit_fn edit, proven_u8str_t *out) {
    proven_allocator_t a = proven_heap_allocator();
    rs_profile_list_t *pl = calloc(1u, sizeof(*pl));
    rs_config_keep_t *keep = calloc(1u, sizeof(*keep));
    rs_global_settings_t gs;
    proven_err_t err = (pl == nullptr || keep == nullptr) ? PROVEN_ERR_NOMEM : PROVEN_OK;
    if (proven_is_ok(err)) err = rs_config_parse_keep(pl, &gs, keep, a, text);
    if (proven_is_ok(err) && edit != nullptr) edit(pl, &gs, keep);
    if (proven_is_ok(err)) err = rs_config_update(text, pl, &gs, keep, a, out);
    free(keep);
    free(pl);
    return err;
}

static bool sec_view_eq(proven_u8str_view_t x, proven_u8str_view_t y) {
    return x.size == y.size && (x.size == 0u || memcmp(x.ptr, y.ptr, x.size) == 0);
}

/* Lines of x and y (split at "\n", endings included) that differ, by position; SIZE_MAX if the
 * line counts differ. */
static size_t sec_lines_differ(proven_u8str_view_t x, proven_u8str_view_t y) {
    size_t diff = 0u, i = 0u, j = 0u;
    while (i < x.size || j < y.size) {
        if (i >= x.size || j >= y.size) return SIZE_MAX;
        size_t ie = i, je = j;
        while (ie < x.size && x.ptr[ie] != '\n') ie += 1u;
        while (je < y.size && y.ptr[je] != '\n') je += 1u;
        if (ie < x.size) ie += 1u;
        if (je < y.size) je += 1u;
        if (ie - i != je - j || memcmp(x.ptr + i, y.ptr + j, ie - i) != 0) diff += 1u;
        i = ie;
        j = je;
    }
    return diff;
}

static void sec_edit_keep_aspect(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)pl; (void)keep;
    gs->keep_aspect = !gs->keep_aspect;
}
static void sec_edit_verbose(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)pl; (void)keep;
    gs->log_verbose = !gs->log_verbose;
}
static void sec_edit_host_b(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)gs; (void)keep;
    rs_profile_t *p = (rs_profile_t *)rs_profile_list_find(pl, PROVEN_LIT("b"));
    if (p != nullptr) snprintf(p->host, sizeof(p->host), "%s", "10.9.9.9");
}
static void sec_edit_clear_wg_b(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)gs; (void)keep;
    rs_profile_t *p = (rs_profile_t *)rs_profile_list_find(pl, PROVEN_LIT("b"));
    if (p != nullptr) p->wg_conf_sealed[0] = '\0';
}
static void sec_edit_clear_wg_tls_ca_b(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)gs; (void)keep;
    rs_profile_t *p = (rs_profile_t *)rs_profile_list_find(pl, PROVEN_LIT("b"));
    if (p == nullptr) return;
    p->wg_conf_sealed[0] = '\0';
    p->use_tls = false;
    snprintf(p->ca_path, sizeof(p->ca_path), "%s", "/ca.pem");
}
static void sec_edit_del_b(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)gs; (void)keep;
    (void)rs_profile_list_remove(pl, PROVEN_LIT("b"));
}
static void sec_edit_add_z(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)gs; (void)keep;
    rs_profile_t z = { .name = "z", .host = "10.0.0.26", .port = 5926u, .use_tls = false };
    (void)rs_profile_list_add_or_update(pl, &z);
}
static void sec_edit_drop_kept(rs_profile_list_t *pl, rs_global_settings_t *gs, rs_config_keep_t *keep) {
    (void)pl; (void)gs;
    rs_config_keep_drop_section(keep, proven_heap_allocator(), 0u);
}

static proven_u8str_view_t sec_u8v(const proven_u8str_t *s) { return proven_u8str_as_view(s); }

static int test_ini_keep(void) {
    proven_allocator_t a = proven_heap_allocator();
    rs_profile_list_t pl;
    rs_global_settings_t gs;
    rs_config_keep_t *keep = calloc(1u, sizeof(*keep));
    SEC_ASSERT(keep != nullptr);
    rs_config_keep_init(keep);

    /* The counterexample: a newer version's over-long tunnel value next to a good profile. The
     * strict parse fails the whole file; the app loads the good one and saves the file unchanged. */
    size_t big_n = RS_PROFILE_WG_CAP + 100u;
    char *big = malloc(big_n + 256u);
    SEC_ASSERT(big != nullptr);
    int hn = snprintf(big, 256u,
                      "[settings]\nscale_mode=fit\nfuture_setting=7\n\n[good]\nhost=10.0.0.1\nport=5900\ntls=1\nca_path=\n"
                      "future_key=abc\n\n[newer]\n# a comment kept with it\nhost=10.0.0.2\nport=5901\nwg_conf_sealed=");
    SEC_ASSERT(hn > 0);
    memset(big + hn, 'Q', big_n);
    memcpy(big + hn + big_n, "\ntls=0\n", 8u);
    proven_u8str_view_t bigv = sec_cview(big);
    SEC_ASSERT(rs_config_parse(&pl, &gs, bigv) != PROVEN_OK);
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, keep, a, bigv) == PROVEN_OK);
    SEC_ASSERT(pl.count == 1u && strcmp(pl.items[0].name, "good") == 0);
    SEC_ASSERT(rs_config_keep_sections(keep) == 1u);
    SEC_ASSERT(strcmp(rs_config_keep_section_at(keep, 0u)->name, "newer") == 0);
    SEC_ASSERT(rs_config_keep_has_section(keep, PROVEN_LIT("newer")));
    SEC_ASSERT(!rs_config_keep_has_section(keep, PROVEN_LIT("good")));
    rs_config_keep_clear(keep, a);
    proven_u8str_t o = { 0 };
    SEC_ASSERT(sec_ini_save(bigv, nullptr, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), bigv));
    proven_u8str_destroy(a, &o);
    SEC_ASSERT(sec_ini_save(bigv, sec_edit_drop_kept, &o) == PROVEN_OK);       /* the grey row's X */
    SEC_ASSERT(!sec_view_has(sec_u8v(&o), "[newer]") && !sec_view_has(sec_u8v(&o), "QQQ"));
    SEC_ASSERT(sec_view_has(sec_u8v(&o), "future_key=abc\n\n") && sec_view_has(sec_u8v(&o), "future_setting=7\n"));
    proven_u8str_destroy(a, &o);
    free(big);

    /* A hand-written file: BOM, comments, CRLF, odd spacing, "True", duplicates, unknown keys and
     * sections, a refused value, lines before the first section, no newline at the end. Saving
     * with nothing changed gives the same bytes. */
    static const char hand[] =
        "\xef\xbb\xbf; my settings\r\n"
        "stray line\r\n"
        "[Settings]\r\n"
        "# window\r\n"
        "keep_aspect = True\r\n"
        "log_verbose=1\r\n"
        "log_verbose = 0\r\n"
        "forced_width=abc\r\n"
        "future_setting = 7\r\n"
        "\r\n"
        "# the first VM\r\n"
        "[a]\r\n"
        "host = 10.0.0.1\r\n"
        "port=5900\r\n"
        "  ; indented comment\r\n"
        "future_key=x\r\n"
        "\r\n"
        "[newer]\r\n"
        "host=10.0.0.2\r\n"
        "port=99999\r\n"
        "\r\n"
        "[b]\r\n"
        "host=10.0.0.3\r\n"
        "port=5902\r\n"
        "tls=0\r\n"
        "wg_conf_sealed=old1\r\n"
        "wg_conf_sealed=old2\r\n"
        "# end of b";
    proven_u8str_view_t hv = sec_cview(hand);
    SEC_ASSERT(sec_ini_save(hv, nullptr, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), hv));
    proven_u8str_destroy(a, &o);

    /* One value changed: one line differs, and it keeps its spelling up to the value. */
    SEC_ASSERT(sec_ini_save(hv, sec_edit_keep_aspect, &o) == PROVEN_OK);
    SEC_ASSERT(sec_lines_differ(sec_u8v(&o), hv) == 1u);
    SEC_ASSERT(sec_view_has(sec_u8v(&o), "\r\nkeep_aspect = 0\r\n"));
    proven_u8str_destroy(a, &o);
    SEC_ASSERT(sec_ini_save(hv, sec_edit_verbose, &o) == PROVEN_OK);          /* the last duplicate */
    SEC_ASSERT(sec_lines_differ(sec_u8v(&o), hv) == 1u);
    SEC_ASSERT(sec_view_has(sec_u8v(&o), "log_verbose=1\r\nlog_verbose = 1\r\n"));
    proven_u8str_destroy(a, &o);
    SEC_ASSERT(sec_ini_save(hv, sec_edit_host_b, &o) == PROVEN_OK);
    SEC_ASSERT(sec_lines_differ(sec_u8v(&o), hv) == 1u);
    SEC_ASSERT(sec_view_has(sec_u8v(&o), "[b]\r\nhost=10.9.9.9\r\n"));
    proven_u8str_destroy(a, &o);

    /* A cleared value removes every line of its key (else the first would come back). */
    SEC_ASSERT(sec_ini_save(hv, sec_edit_clear_wg_b, &o) == PROVEN_OK);
    SEC_ASSERT(!sec_view_has(sec_u8v(&o), "wg_conf_sealed"));
    SEC_ASSERT(sec_view_has(sec_u8v(&o), "tls=0\r\n# end of b"));
    proven_u8str_destroy(a, &o);

    /* A key cleared in the same save as others that go after it: the others still land, also
     * when the cleared line was the last one and had no line ending. */
    static const char wg_last[] = "[b]\nhost=h\nport=1\nwg_conf_sealed=old";
    SEC_ASSERT(sec_ini_save(sec_cview(wg_last), sec_edit_clear_wg_tls_ca_b, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), sec_cview("[b]\nhost=h\nport=1\ntls=0\nca_path=/ca.pem\n")));
    proven_u8str_destroy(a, &o);

    /* A deleted profile takes its section (header to next header); the rest stays. */
    SEC_ASSERT(sec_ini_save(hv, sec_edit_del_b, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), (proven_u8str_view_t){ .ptr = hv.ptr, .size = (size_t)(strstr(hand, "[b]") - hand) }));
    proven_u8str_destroy(a, &o);

    /* A new profile goes at the end, in the file's line ending, after a newline and a blank line. */
    SEC_ASSERT(sec_ini_save(hv, sec_edit_add_z, &o) == PROVEN_OK);
    {
        proven_u8str_view_t ov = sec_u8v(&o);
        SEC_ASSERT(ov.size > hv.size && memcmp(ov.ptr, hv.ptr, hv.size) == 0);
        SEC_ASSERT(sec_view_eq(proven_u8str_view_slice(ov, hv.size, ov.size - hv.size),
                               sec_cview("\r\n\r\n[z]\r\nhost=10.0.0.26\r\nport=5926\r\ntls=0\r\nca_path=\r\n")));
    }
    proven_u8str_destroy(a, &o);

    /* A changed setting with no line yet goes after the last key line of [settings]. */
    static const char few[] = "[settings]\nscale_mode=fit\n# trailing comment\n\n[a]\nhost=h\nport=1\n";
    SEC_ASSERT(sec_ini_save(sec_cview(few), sec_edit_keep_aspect, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), sec_cview("[settings]\nscale_mode=fit\nkeep_aspect=1\n# trailing comment\n\n[a]\nhost=h\nport=1\n")));
    proven_u8str_destroy(a, &o);
    /* No [settings] at all: a new one at the end with only what changed. */
    static const char noset[] = "# only a profile\n[a]\nhost=h\nport=1";
    SEC_ASSERT(sec_ini_save(sec_cview(noset), sec_edit_keep_aspect, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), sec_cview("# only a profile\n[a]\nhost=h\nport=1\n\n[settings]\nkeep_aspect=1\n")));
    proven_u8str_destroy(a, &o);

    /* Two readable sections of one name: the parser keeps the last, so the last is patched; a
     * delete removes both. */
    static const char dup[] = "[b]\nhost=1.1.1.1\nport=1\n[b]\nhost=2.2.2.2\nport=2\n";
    SEC_ASSERT(sec_ini_save(sec_cview(dup), sec_edit_host_b, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), sec_cview("[b]\nhost=1.1.1.1\nport=1\n[b]\nhost=10.9.9.9\nport=2\n")));
    proven_u8str_destroy(a, &o);
    SEC_ASSERT(sec_ini_save(sec_cview(dup), sec_edit_del_b, &o) == PROVEN_OK);
    SEC_ASSERT(sec_u8v(&o).size == 0u);
    proven_u8str_destroy(a, &o);

    /* A password typed into the file is never read, and its line stays as written (owner 1b). */
    static const char secrets[] =
        "password=lead1\n[settings]\nPassword = s1\nlog_verbose=1\n[p]\nhost=10.0.0.1\nport=5900\npassword=p1\nticket=t1\nx=1\n"
        "[q]\nhost=10.0.0.2\nport=0\npasswd=q1\ntoken = q2\ny=2\n";
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, keep, a, sec_cview(secrets)) == PROVEN_OK);
    SEC_ASSERT(pl.count == 1u && strcmp(pl.items[0].name, "p") == 0);   /* the password line does not spoil [p] */
    rs_config_keep_clear(keep, a);
    SEC_ASSERT(sec_ini_save(sec_cview(secrets), nullptr, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), sec_cview(secrets)));
    proven_u8str_destroy(a, &o);
    SEC_ASSERT(sec_ini_save(sec_cview(secrets), sec_edit_verbose, &o) == PROVEN_OK);
    SEC_ASSERT(sec_lines_differ(sec_u8v(&o), sec_cview(secrets)) == 1u && sec_view_has(sec_u8v(&o), "Password = s1\n"));
    proven_u8str_destroy(a, &o);

    /* More profiles than the list holds: the extra one is listed as unreadable and stays. */
    char many[40u * 48u];
    size_t mn = 0u;
    for (unsigned i = 0u; i < RS_MAX_PROFILES + 1u; ++i) {
        int w = snprintf(many + mn, sizeof(many) - mn, "[p%u]\nhost=10.0.0.%u\nport=5900\n", i, i + 1u);
        SEC_ASSERT(w > 0);
        mn += (size_t)w;
    }
    proven_u8str_view_t manyv = { .ptr = (const uint8_t *)many, .size = mn };
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, keep, a, manyv) == PROVEN_OK);
    SEC_ASSERT(pl.count == RS_MAX_PROFILES && rs_config_keep_sections(keep) == 1u);
    rs_config_keep_clear(keep, a);
    SEC_ASSERT(sec_ini_save(manyv, nullptr, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), manyv));
    proven_u8str_destroy(a, &o);

    /* More unreadable sections than the list names: all stay, the extra ones are only counted. */
    size_t bn = (RS_CONFIG_KEEP_MAX + 4u) * 24u;
    char *bad = malloc(bn);
    SEC_ASSERT(bad != nullptr);
    size_t bl = 0u;
    for (unsigned i = 0u; i < RS_CONFIG_KEEP_MAX + 4u; ++i) {
        int w = snprintf(bad + bl, bn - bl, "[x%u]\nport=0\n", i);
        SEC_ASSERT(w > 0);
        bl += (size_t)w;
    }
    proven_u8str_view_t badv = { .ptr = (const uint8_t *)bad, .size = bl };
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, keep, a, badv) == PROVEN_OK);
    SEC_ASSERT(rs_config_keep_sections(keep) == RS_CONFIG_KEEP_MAX && keep->unlisted == 4u);
    rs_config_keep_clear(keep, a);
    SEC_ASSERT(sec_ini_save(badv, nullptr, &o) == PROVEN_OK);
    SEC_ASSERT(sec_view_eq(sec_u8v(&o), badv));
    proven_u8str_destroy(a, &o);
    free(bad);

    /* Not text: refused, nothing named, outputs untouched. */
    rs_profile_list_init(&pl);
    const char nul_ini[24] = "[a]\nhost=x\0y\nport=5900\n";
    proven_u8str_view_t nulv = { .ptr = (const uint8_t *)nul_ini, .size = sizeof(nul_ini) };
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, keep, a, nulv) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(keep->count == 0u && pl.count == 0u);
    SEC_ASSERT(rs_config_update(nulv, &pl, &gs, nullptr, a, &o) == PROVEN_ERR_INVALID_FORMAT);
    /* An empty file (no bytes, no pointer) with nothing changed stays empty. */
    rs_settings_defaults(&gs);
    SEC_ASSERT(rs_config_update((proven_u8str_view_t){ 0 }, &pl, &gs, nullptr, a, &o) == PROVEN_OK);
    SEC_ASSERT(sec_u8v(&o).size == 0u);
    proven_u8str_destroy(a, &o);

    /* Fuzz: files made of random lines. Saved unchanged, the bytes are the same. Saved after
     * random edits, the file reads back as the edited values, and (no profile deleted) every
     * comment line is still there. */
    static const char *const pool[] = {
        "[settings]", "[Settings]", "[a]", "[b]", "[c]", "[A]", "[B]", "[bad]", "[", "[]", "",
        "# c1", "; c2", "  # c3", "stray", "keep_aspect=1", "keep_aspect = True", "log_verbose=0",
        "scale_mode=fit", "scale_mode=future", "forced_width=12", "forced_width=x", "unknown=1",
        "host=10.0.0.1", "host = h2", "port=5900", "port=0", "port= 77", "tls=1", "tls=maybe",
        "ca_path=/c", "wg_conf_sealed=s", "x=", "=y", "password=pw", "Token = t",
    };
    const size_t npool = sizeof(pool) / sizeof(pool[0]);
    char fz[4096];
    uint32_t rng = 0x2468aceu;
    rs_profile_list_t *ep = calloc(1u, sizeof(*ep));
    rs_profile_list_t *rp = calloc(1u, sizeof(*rp));
    SEC_ASSERT(ep != nullptr && rp != nullptr);
    for (int it = 0; it < 4000; ++it) {
        size_t n = 0u;
        rng = rng * 1664525u + 1013904223u;
        int nl = 1 + (int)((rng >> 8) % 30u);
        bool crlf = ((rng >> 4) & 1u) != 0u;
        for (int l = 0; l < nl; ++l) {
            rng = rng * 1664525u + 1013904223u;
            const char *ln = pool[(rng >> 8) % npool];
            size_t ll = strlen(ln);
            memcpy(fz + n, ln, ll);
            n += ll;
            bool last_bare = (l == nl - 1) && ((rng >> 3) & 1u) != 0u;
            if (!last_bare) {
                if (crlf) fz[n++] = '\r';
                fz[n++] = '\n';
            }
        }
        proven_u8str_view_t fv = { .ptr = (const uint8_t *)fz, .size = n };
        SEC_ASSERT(sec_ini_save(fv, nullptr, &o) == PROVEN_OK);
        if (!sec_view_eq(sec_u8v(&o), fv)) {
            fprintf(stderr, "ini fuzz case %d changed on an unchanged save:\n%.*s\n", it, (int)n, fz);
            return 1;
        }
        proven_u8str_destroy(a, &o);

        rs_global_settings_t es;
        rs_config_keep_init(keep);
        SEC_ASSERT(rs_config_parse_keep(ep, &es, keep, a, fv) == PROVEN_OK);
        rng = rng * 1664525u + 1013904223u;
        uint32_t r = rng >> 8;
        bool deleted = false;
        if (r & 1u) es.keep_aspect = !es.keep_aspect;
        if (r & 2u) es.forced_width = (r >> 10) % 4000u;
        if (r & 4u) es.scale_mode = (es.scale_mode == RS_SCALE_FIT) ? RS_SCALE_ONE_TO_ONE : RS_SCALE_FIT;
        if ((r & 8u) && ep->count > 0u) {
            rs_profile_t *p = &ep->items[(r >> 12) % ep->count];
            snprintf(p->host, sizeof(p->host), "10.1.%u.%u", (r >> 4) % 200u, (r >> 14) % 200u);
            if (r & 16u) p->wg_conf_sealed[0] = '\0';
            if (r & 32u) p->use_tls = !p->use_tls;
        }
        if ((r & 64u) && ep->count > 0u) {
            (void)rs_profile_list_remove(ep, proven_u8str_view_from_cstr(ep->items[(r >> 16) % ep->count].name));
            deleted = true;
        }
        if (r & 128u) {
            rs_profile_t nz = { .name = "new1", .host = "10.0.0.99", .port = 5999u, .use_tls = true };
            (void)rs_profile_list_add_or_update(ep, &nz);
        }
        if ((r & 256u) && rs_config_keep_sections(keep) > 0u) {
            rs_config_keep_drop_section(keep, a, 0u);
            deleted = true;
        }
        SEC_ASSERT(rs_config_update(fv, ep, &es, keep, a, &o) == PROVEN_OK);
        rs_config_keep_t *k2 = calloc(1u, sizeof(*k2));
        rs_global_settings_t rs2;
        SEC_ASSERT(k2 != nullptr && rs_config_parse_keep(rp, &rs2, k2, a, sec_u8v(&o)) == PROVEN_OK);
        free(k2);
        proven_u8str_t f1 = { 0 }, f2 = { 0 };
        SEC_ASSERT(rs_config_format(ep, &es, a, &f1) == PROVEN_OK);
        SEC_ASSERT(rs_config_format(rp, &rs2, a, &f2) == PROVEN_OK);
        if (!sec_u8eq(&f1, &f2)) {
            proven_u8str_view_t v1 = sec_u8v(&f1), v2 = sec_u8v(&f2), ov = sec_u8v(&o);
            fprintf(stderr, "ini fuzz case %d (edit %u) reads back wrong:\n--in\n%.*s\n--out\n%.*s\n--want\n%.*s\n--got\n%.*s\n",
                    it, (unsigned)(r & 511u), (int)n, fz, (int)ov.size, (const char *)ov.ptr,
                    (int)v1.size, (const char *)v1.ptr, (int)v2.size, (const char *)v2.ptr);
            return 1;
        }
        if (!deleted) {
            static const char *const comments[] = { "# c1", "; c2", "  # c3", "stray" };
            for (size_t c = 0u; c < 4u; ++c) {
                size_t want = 0u, got = 0u;
                proven_u8str_view_t ov = sec_u8v(&o);
                for (size_t i = 0u; i + strlen(comments[c]) <= n; ++i) {
                    if (memcmp(fz + i, comments[c], strlen(comments[c])) == 0) want += 1u;
                }
                for (size_t i = 0u; i + strlen(comments[c]) <= ov.size; ++i) {
                    if (memcmp(ov.ptr + i, comments[c], strlen(comments[c])) == 0) got += 1u;
                }
                SEC_ASSERT(got == want);
            }
        }
        proven_u8str_destroy(a, &f1);
        proven_u8str_destroy(a, &f2);
        proven_u8str_destroy(a, &o);
    }
    free(rp);
    free(ep);
    free(keep);
    return 0;
}

static bool sec_copy_taken(void *ctx, proven_u8str_view_t name) {
    const char *t = (const char *)ctx;
    return proven_u8str_view_eq_ascii_ci(proven_u8str_view_from_cstr(t), name) != 0;
}

static bool sec_copy_all_taken(void *ctx, proven_u8str_view_t name) {
    (void)ctx;
    (void)name;
    return true;
}

/* A duplicated profile gets a free "(copy)" name that always fits and validates. */
static int test_profile_copy_name(void) {
    rs_profile_list_t pl;
    rs_profile_list_init(&pl);
    rs_profile_t p;
    memset(&p, 0, sizeof(p));
    snprintf(p.name, sizeof(p.name), "web");
    snprintf(p.host, sizeof(p.host), "example.test");
    p.port = 5900u;
    SEC_ASSERT(proven_is_ok(rs_profile_list_add_or_update(&pl, &p)));
    char out[RS_PROFILE_NAME_CAP];
    SEC_ASSERT(rs_profile_copy_name(&pl, "web", nullptr, nullptr, out));
    SEC_ASSERT(strcmp(out, "web (copy)") == 0);
    snprintf(p.name, sizeof(p.name), "WEB (COPY)");   /* ASCII case ignored */
    SEC_ASSERT(proven_is_ok(rs_profile_list_add_or_update(&pl, &p)));
    SEC_ASSERT(rs_profile_copy_name(&pl, "web", nullptr, nullptr, out));
    SEC_ASSERT(strcmp(out, "web (copy 2)") == 0);
    SEC_ASSERT(rs_profile_copy_name(&pl, "web", sec_copy_taken, (void *)"Web (Copy 2)", out));
    SEC_ASSERT(strcmp(out, "web (copy 3)") == 0);       /* a kept section's name is not reused */
    SEC_ASSERT(!rs_profile_copy_name(&pl, "web", sec_copy_all_taken, nullptr, out));
    SEC_ASSERT(out[0] == '\0');
    SEC_ASSERT(!rs_profile_copy_name(&pl, "", nullptr, nullptr, out));

    /* the longest names: ASCII, 3-byte characters, inner spaces at the cut */
    char longest[RS_PROFILE_NAME_CAP];
    memset(longest, 'x', RS_PROFILE_NAME_CAP - 1u);
    longest[RS_PROFILE_NAME_CAP - 1u] = '\0';
    SEC_ASSERT(rs_profile_copy_name(&pl, longest, nullptr, nullptr, out));
    SEC_ASSERT(strlen(out) == RS_PROFILE_NAME_CAP - 1u);
    SEC_ASSERT(strcmp(out + RS_PROFILE_NAME_CAP - 1u - 7u, " (copy)") == 0);
    char hangul[RS_PROFILE_NAME_CAP] = { 0 };
    for (size_t i = 0u; i + 3u < RS_PROFILE_NAME_CAP; i += 3u) memcpy(hangul + i, "\xea\xb0\x80", 3u);
    SEC_ASSERT(rs_profile_copy_name(&pl, hangul, nullptr, nullptr, out));
    size_t base = strlen(out) - 7u;
    SEC_ASSERT(base % 3u == 0u && base > 0u);           /* no character split */
    SEC_ASSERT(memcmp(out, hangul, base) == 0 && strcmp(out + base, " (copy)") == 0);
    char spaced[RS_PROFILE_NAME_CAP];
    memset(spaced, ' ', RS_PROFILE_NAME_CAP - 1u);
    spaced[0] = 'a';
    spaced[RS_PROFILE_NAME_CAP - 2u] = 'b';
    spaced[RS_PROFILE_NAME_CAP - 1u] = '\0';
    SEC_ASSERT(rs_profile_copy_name(&pl, spaced, nullptr, nullptr, out));
    SEC_ASSERT(strcmp(out, "a (copy)") == 0);           /* no space before the suffix twice */

    /* every name made for every length validates as a profile name */
    for (size_t len = 1u; len < RS_PROFILE_NAME_CAP; ++len) {
        char src[RS_PROFILE_NAME_CAP] = { 0 };
        for (size_t i = 0u; i < len; ++i) src[i] = (char)('a' + (i % 26u));
        rs_profile_t q = p;
        SEC_ASSERT(rs_profile_copy_name(&pl, src, nullptr, nullptr, q.name));
        SEC_ASSERT(proven_is_ok(rs_profile_validate(&q)));
        SEC_ASSERT(proven_is_ok(rs_profile_list_add_or_update(&pl, &q)) || pl.count == RS_MAX_PROFILES);
    }
    return 0;
}

/* Image descriptor + inline 32-bit top-down 2x2 BITMAP; returns its size. */
static size_t sec_put_bitmap_2x2(uint8_t *p, uint64_t id, uint8_t flags, uint32_t px) {
    memset(p, 0, 18u + 18u + 16u);
    rs_put_u64_le(p, id);
    p[8] = RS_SPICE_IMAGE_TYPE_BITMAP;
    p[9] = flags;
    rs_put_u32_le(p + 10, 2u);
    rs_put_u32_le(p + 14, 2u);
    p[18] = RS_SPICE_BITMAP_FMT_32BIT;
    p[19] = 4u;                          /* TOP_DOWN */
    rs_put_u32_le(p + 20, 2u);
    rs_put_u32_le(p + 24, 2u);
    rs_put_u32_le(p + 28, 8u);
    for (size_t i = 0u; i < 4u; ++i) rs_put_u32_le(p + 36u + i * 4u, px);
    return 52u;
}

static size_t sec_put_from_cache(uint8_t *p, uint64_t id) {
    memset(p, 0, 18u);
    rs_put_u64_le(p, id);
    p[8] = RS_SPICE_IMAGE_TYPE_FROM_CACHE;
    return 18u;
}

/* One message names a cached image (as mask or source) and then carries another image that
 * replaces that cache entry: the first must not be read after the cache frees it (ASan). */
static int test_cached_image_replaced_in_same_msg(void) {
    rs_display_state_t st;
    rs_display_init(&st, proven_heap_allocator(), 1024u * 1024u);
    uint8_t sc[20] = { 0 };
    rs_put_u32_le(sc + 4, 2u);
    rs_put_u32_le(sc + 8, 2u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);
    const uint8_t cache_me = RS_SPICE_IMAGE_FLAG_CACHE_ME;

    /* DRAW_COPY that caches id 5 */
    uint8_t m[256] = { 0 };
    sec_put_rect(m + 4, 0, 0, 2, 2);
    rs_put_u32_le(m + 21, 57u);
    sec_put_rect(m + 25, 0, 0, 2, 2);
    rs_put_u16_le(m + 41, RS_SPICE_ROPD_OP_PUT);
    size_t n = 57u + sec_put_bitmap_2x2(m + 57, 5u, cache_me, 0x00ffffffu);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = m, .size = n }) == PROVEN_OK);

    /* DRAW_COPY: mask = cached id 5, source replaces id 5 */
    n = 57u + sec_put_bitmap_2x2(m + 57, 5u, cache_me, 0x00112233u);
    rs_put_u32_le(m + 53, (uint32_t)n);
    n += sec_put_from_cache(m + n, 5u);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = m, .size = n }) == PROVEN_OK);
    const rs_surface_t *prim = rs_display_primary(&st);
    SEC_ASSERT(prim != nullptr && rs_get_u32_le(prim->pixels) == 0xff112233u);

    /* DRAW_FILL: mask = cached id 5, pattern brush replaces id 5 */
    uint8_t f[256] = { 0 };
    sec_put_rect(f + 4, 0, 0, 2, 2);
    f[21] = RS_SPICE_BRUSH_PATTERN;
    rs_put_u32_le(f + 22, 49u);
    rs_put_u16_le(f + 34, RS_SPICE_ROPD_OP_PUT);
    n = 49u + sec_put_bitmap_2x2(f + 49, 5u, cache_me, 0x00445566u);
    rs_put_u32_le(f + 45, (uint32_t)n);
    n += sec_put_from_cache(f + n, 5u);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = f, .size = n }) == PROVEN_OK);
    SEC_ASSERT(rs_get_u32_le(prim->pixels + 12u) == 0xff445566u);

    /* DRAW_OPAQUE: source = cached id 5, pattern brush replaces id 5 */
    uint8_t o[256] = { 0 };
    sec_put_rect(o + 4, 0, 0, 2, 2);
    sec_put_rect(o + 25, 0, 0, 2, 2);
    o[41] = RS_SPICE_BRUSH_PATTERN;
    rs_put_u16_le(o + 54, RS_SPICE_ROPD_OP_PUT);
    rs_put_u32_le(o + 42, 70u);
    n = 70u + sec_put_bitmap_2x2(o + 70, 5u, cache_me, 0x00010203u);
    rs_put_u32_le(o + 21, (uint32_t)n);
    n += sec_put_from_cache(o + n, 5u);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_OPAQUE,
        (proven_mem_view_t){ .ptr = o, .size = n }) == PROVEN_OK);
    SEC_ASSERT(rs_get_u32_le(prim->pixels) == 0xff445566u);
    rs_display_destroy(&st);
    return 0;
}

/* Saves `text` after moving profile `from` to place `to` and compares the file with `want`. */
static int sec_reorder(const char *text, size_t from, size_t to, const char *want) {
    proven_allocator_t a = proven_heap_allocator();
    static rs_profile_list_t pl, again;
    static rs_config_keep_t keep, keep2;
    rs_global_settings_t gs;
    rs_config_keep_init(&keep);
    rs_config_keep_init(&keep2);
    SEC_ASSERT(rs_config_parse_keep(&pl, &gs, &keep, a, proven_u8str_view_from_cstr(text)) == PROVEN_OK);
    SEC_ASSERT(rs_profile_list_move(&pl, from, to));
    proven_u8str_t o = { 0 };
    SEC_ASSERT(rs_config_update(proven_u8str_view_from_cstr(text), &pl, &gs, &keep, a, &o) == PROVEN_OK);
    proven_u8str_view_t ov = proven_u8str_as_view(&o);
    if (ov.size != strlen(want) || memcmp(ov.ptr, want, ov.size) != 0) {
        fprintf(stderr, "reorder gave:\n%.*s\n", (int)ov.size, (const char *)ov.ptr);
        return 1;
    }
    SEC_ASSERT(rs_config_parse_keep(&again, &gs, &keep2, a, ov) == PROVEN_OK);
    SEC_ASSERT(again.count == pl.count && keep2.count == keep.count);
    for (size_t i = 0u; i < pl.count; ++i) SEC_ASSERT(memcmp(&again.items[i], &pl.items[i], sizeof(pl.items[i])) == 0);
    proven_u8str_destroy(a, &o);
    return 0;
}

/* Changing the order of saved connections moves whole sections in the file, nothing else. */
static int test_profile_reorder(void) {
    static rs_profile_list_t pl;
    rs_profile_list_init(&pl);
    rs_profile_t p = { .host = "h", .port = 1u };
    for (char c = 'a'; c <= 'd'; ++c) {
        p.name[0] = c;
        SEC_ASSERT(rs_profile_list_add_or_update(&pl, &p) == PROVEN_OK);
    }
    SEC_ASSERT(rs_profile_list_move(&pl, 0u, 2u));      /* b c a d */
    SEC_ASSERT(pl.items[0].name[0] == 'b' && pl.items[1].name[0] == 'c' && pl.items[2].name[0] == 'a');
    SEC_ASSERT(rs_profile_list_move(&pl, 3u, 0u));      /* d b c a */
    SEC_ASSERT(pl.items[0].name[0] == 'd' && pl.items[3].name[0] == 'a' && pl.count == 4u);
    SEC_ASSERT(!rs_profile_list_move(&pl, 4u, 0u) && !rs_profile_list_move(&pl, 0u, 4u));
    SEC_ASSERT(!rs_profile_list_move(nullptr, 0u, 0u));

    /* BOM, CRLF, own comments, unknown keys, an unreadable section and [settings] in between, no last
     * newline: the comment right above a header goes with it, blank lines and other sections stay. */
    if (sec_reorder("\xef\xbb\xbf# file note\r\n\r\n# about a\r\n[a]\r\nhost = 10.0.0.1\r\nport=1\r\nfuture=x\r\n\r\n"
                    "[bad]\r\nport=0\r\n\r\n[settings]\r\nlog_verbose=1\r\n\r\n\r\n; about b\r\n[b]\r\nhost=10.0.0.2\r\nport=2",
                    0u, 1u,
                    "\xef\xbb\xbf# file note\r\n\r\n; about b\r\n[b]\r\nhost=10.0.0.2\r\nport=2\r\n\r\n"
                    "[bad]\r\nport=0\r\n\r\n[settings]\r\nlog_verbose=1\r\n\r\n\r\n# about a\r\n[a]\r\nhost = 10.0.0.1\r\nport=1\r\nfuture=x\r\n") != 0) return 1;
    /* Two sections of one name move together, in their order (the last one counts). */
    if (sec_reorder("[a]\nhost=1\nport=1\n[b]\nhost=2\nport=2\n[a]\nhost=3\nport=3\n", 1u, 0u,
                    "[b]\nhost=2\nport=2\n[a]\nhost=1\nport=1\n[a]\nhost=3\nport=3\n") != 0) return 1;
    /* Moved to its own place: byte-identical. */
    if (sec_reorder("[a]\nhost=1\nport=1\n\n[b]\nhost=2\nport=2", 1u, 1u,
                    "[a]\nhost=1\nport=1\n\n[b]\nhost=2\nport=2") != 0) return 1;
    return 0;
}

/* An allocator that fails at the `fail_at`-th allocation (1: the first), and one look at what is freed. */
typedef struct {
    proven_allocator_t heap;
    uint32_t count, fail_at;
    const uint8_t *secret;
    size_t secret_size;
    bool leaked;
} sec_alloc_t;
static proven_result_mem_mut_t sec_alloc(void *ctx, size_t size, size_t align) {
    sec_alloc_t *a = ctx;
    if (++a->count == a->fail_at) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t m = a->heap.alloc_fn(a->heap.ctx, size, align);
    if (proven_is_ok(m.err) && a->secret_size != 0u && size == a->secret_size) a->secret = m.value.ptr;
    return m;
}
static void sec_free(void *ctx, void *ptr) {
    sec_alloc_t *a = ctx;
    if (ptr != nullptr && ptr == a->secret) {
        for (size_t i = 0u; i < a->secret_size; ++i) a->leaked = a->leaked || a->secret[i] != 0u;
        a->secret = nullptr;
    }
    a->heap.free_fn(a->heap.ctx, ptr);
}
static proven_allocator_t sec_allocator(sec_alloc_t *a) {
    a->heap = proven_heap_allocator();
    proven_allocator_t r = a->heap;
    r.ctx = a;
    r.alloc_fn = sec_alloc;
    r.free_fn = sec_free;
    return r;
}

static proven_err_t sec_surface(rs_display_state_t *st, uint32_t id, uint32_t w, uint32_t h) {
    uint8_t sc[20];
    rs_put_u32_le(sc + 0, id);
    rs_put_u32_le(sc + 4, w);
    rs_put_u32_le(sc + 8, h);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, id == 0u ? RS_SPICE_SURFACE_FLAG_PRIMARY : 0u);
    return rs_display_handle_msg(st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE, (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) });
}

/* RFC-0006 M-01: all surfaces together have a limit. */
static int test_surface_total(void) {
    rs_display_state_t st;
    rs_display_init(&st, proven_heap_allocator(), 256u * 256u * 4u);
    for (uint32_t i = 0u; i < RS_DISPLAY_TOTAL_SURFACES; ++i) SEC_ASSERT(sec_surface(&st, i, 256u, 256u) == PROVEN_OK);
    SEC_ASSERT(sec_surface(&st, 100u, 1u, 1u) == PROVEN_ERR_LIMIT);
    SEC_ASSERT(sec_surface(&st, 3u, 256u, 256u) == PROVEN_OK);   /* in place of the old one */
    uint8_t id[4];
    rs_put_u32_le(id, 5u);
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY, (proven_mem_view_t){ .ptr = id, .size = 4u }) == PROVEN_OK);
    SEC_ASSERT(sec_surface(&st, 100u, 1u, 1u) == PROVEN_OK);
    rs_display_destroy(&st);
    return 0;
}

/* RFC-0006 L-03: a copy of the surface onto itself that finds no memory is an error, not a success. */
static int test_self_copy_nomem(void) {
    sec_alloc_t a = { 0 };
    rs_display_state_t st;
    rs_display_init(&st, sec_allocator(&a), 1024u * 1024u);
    SEC_ASSERT(sec_surface(&st, 0u, 8u, 8u) == PROVEN_OK);
    uint8_t m[21 + 20 + 3 + 13 + 22] = { 0 };
    const uint32_t img = 57u;
    sec_put_rect(m + 4, 0, 0, 4, 4);
    rs_put_u32_le(m + 21, img);
    sec_put_rect(m + 25, 1, 1, 5, 5);
    rs_put_u16_le(m + 41, RS_SPICE_ROPD_OP_PUT);
    m[img + 8u] = RS_SPICE_IMAGE_TYPE_SURFACE;
    rs_put_u32_le(m + img + 10u, 8u);
    rs_put_u32_le(m + img + 14u, 8u);
    proven_mem_view_t v = { .ptr = m, .size = sizeof(m) };
    a.count = 0u;
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_COPY, v) == PROVEN_OK);
    SEC_ASSERT(a.count > 0u);
    a.fail_at = a.count;
    a.count = 0u;
    SEC_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_DRAW_COPY, v) == PROVEN_ERR_NOMEM);
    rs_display_destroy(&st);
    return 0;
}

/* RFC-0006 L-04: a GLZ image that cannot be kept for later ones is an error. */
static int test_glz_insert_nomem(void) {
    uint8_t msg[64] = { 0 };
    size_t p = sec_build_glz_hdr(msg + 4u, 8u | 0x10u, 1u, 1u, 4u, 5u, 0u);
    msg[4u + p++] = 0u;
    msg[4u + p++] = 1u; msg[4u + p++] = 2u; msg[4u + p++] = 3u;
    rs_put_u32_le(msg, (uint32_t)p);
    uint32_t fails = 0u;
    for (uint32_t at = 1u;; ++at) {
        sec_alloc_t a = { .fail_at = at };
        proven_allocator_t alloc = sec_allocator(&a);
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 1024u * 1024u);
        uint8_t out[4] = { 0 };
        proven_err_t err = rs_decode_lz(alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 5u, (proven_mem_view_t){ .ptr = msg, .size = 4u + p },
                                        0u, 1u, 1u, &dict, out, sizeof(out));
        bool kept = rs_glz_dict_find(&dict, 5u) != nullptr;
        bool failed = a.count >= at;
        rs_glz_dict_reset(alloc, &dict);
        SEC_ASSERT(failed ? err == PROVEN_ERR_NOMEM && !kept : err == PROVEN_OK && kept);
        if (!failed) break;
        ++fails;
    }
    SEC_ASSERT(fails >= 2u);   /* the table and the image */
    return 0;
}

typedef struct { uint32_t calls, fail_after; } sec_wr_t;
static proven_result_size_t sec_read(void *ctx, proven_mem_mut_t dst, proven_net_deadline_t until) {
    (void)ctx; (void)dst; (void)until;
    return (proven_result_size_t){ .err = PROVEN_ERR_EOF };
}
static proven_result_size_t sec_write(void *ctx, proven_mem_view_t src, proven_net_deadline_t until) {
    (void)until;
    sec_wr_t *w = ctx;
    if (++w->calls > w->fail_after) return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT };
    return (proven_result_size_t){ .err = PROVEN_OK, .value = src.size };
}

/* RFC-0006 L-01: nothing is written after a failed write, and what is still down stays marked. */
static int test_release_all_stops(void) {
    rs_input_tracker_t trk;
    rs_input_tracker_init(&trk);
    rs_input_tracker_on_key(&trk, 0x1du, true);
    rs_input_tracker_on_key(&trk, 0x1eu, true);
    rs_input_tracker_on_key(&trk, 0x53e0u, true);
    sec_wr_t w = { .fail_after = 3u };   /* one key, then only the header of the next (header and body: two writes) */
    rs_spice_channel_t ch = { 0 };
    ch.transport = (proven_transport_t){ .ctx = &w, .read_fn = sec_read, .write_fn = sec_write };
    ch.mini_header = true;
    SEC_ASSERT(rs_input_tracker_release_all(&trk, &ch, proven_net_deadline_in(1000u)) == PROVEN_ERR_TIMEOUT);
    SEC_ASSERT(w.calls == 4u);
    uint32_t left[8], mask = 0u;
    SEC_ASSERT(rs_input_tracker_drain(&trk, left, 8u, &mask) == 2u);
    return 0;
}

static proven_err_t sec_agent_cb(void *ctx, uint32_t type, uint64_t opaque, proven_mem_view_t payload) {
    (void)type; (void)opaque;
    *(size_t *)ctx += payload.size;
    return PROVEN_OK;
}

/* RFC-0006 L-06: a received agent message (the clipboard) is wiped before its memory is given back. */
static int test_agent_rx_wiped(void) {
    sec_alloc_t a = { .secret_size = 333u };
    rs_vdagent_rx_t rx;
    rs_vdagent_rx_init(&rx, sec_allocator(&a), 65536u);
    uint8_t m[20 + 333];
    memset(m, 'S', sizeof(m));
    rs_put_u32_le(m + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(m + 4, RS_VD_AGENT_CLIPBOARD);
    rs_put_u64_le(m + 8, 0u);
    rs_put_u32_le(m + 16, 333u);
    size_t got = 0u;
    SEC_ASSERT(rs_vdagent_rx_feed(&rx, (proven_mem_view_t){ .ptr = m, .size = sizeof(m) }, sec_agent_cb, &got) == PROVEN_OK);
    SEC_ASSERT(got == 333u && a.secret == nullptr && !a.leaked);
    rs_vdagent_rx_destroy(&rx);
    return 0;
}

static int test_win_name(void) {
    static const char *const dev[] = { "con", "NUL.txt", "Aux .c", "com0", "LPT9.tar.gz", "COM\xc2\xb9", "lpt\xc2\xb3.x" };
    static const char *const ok[] = { "", "co", "cone", "com", "com10", "comx", ".con", "COM\xc2\xb4", "nul_", "xCON" };
    for (size_t i = 0u; i < sizeof(dev) / sizeof(dev[0]); ++i) SEC_ASSERT(rs_win_name_is_device(dev[i], strlen(dev[i])));
    for (size_t i = 0u; i < sizeof(ok) / sizeof(ok[0]); ++i) SEC_ASSERT(!rs_win_name_is_device(ok[i], strlen(ok[i])));
    return 0;
}

int test_security_run_all(void) {
    if (test_surface_total() != 0) return 1;
    if (test_self_copy_nomem() != 0) return 1;
    if (test_glz_insert_nomem() != 0) return 1;
    if (test_release_all_stops() != 0) return 1;
    if (test_agent_rx_wiped() != 0) return 1;
    if (test_win_name() != 0) return 1;
    if (test_profile_reorder() != 0) return 1;
    if (test_cached_image_replaced_in_same_msg() != 0) return 1;
    if (test_c01_copy_bits_overflow_and_clip() != 0) return 1;
    if (test_c02_quic_cross_line_rle() != 0) return 1;
    if (test_c06_h06_h07_h08_display_hardening() != 0) return 1;
    if (test_h01_h04_h05_spice_conn_hardening() != 0) return 1;
    if (test_h09_h10_da_vdagent_and_settings() != 0) return 1;
    if (test_r2_glz_and_bitmap() != 0) return 1;
    if (test_r2_quic_and_rsa() != 0) return 1;
    if (test_r2_protocol_msg_list_and_ack() != 0) return 1;
    if (test_r2_display_hardening() != 0) return 1;
    if (test_r2_vdagent_inputs_cursor() != 0) return 1;
    if (test_r3_ini_and_config_hardening() != 0) return 1;
    if (test_toolbar_handle_settings() != 0) return 1;
    if (test_ini_keep() != 0) return 1;
    if (test_profile_copy_name() != 0) return 1;
    if (test_batch2_link_and_conn_hardening() != 0) return 1;
    printf("rubraspice test_security: all RFC-0002/0003 adversarial tests passed\n");
    return 0;
}
