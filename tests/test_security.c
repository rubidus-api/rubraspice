/* SPDX-License-Identifier: MIT */
#include "test_security.h"

#include "proven.h"
#include "rs_codec.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_img_decoders.h"
#include "rs_inputs.h"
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

typedef struct {
    uint32_t destroyed_ids[16];
    size_t   destroy_count;
    size_t   destroy_all_count;
} sec_stream_cb_ctx_t;

static void sec_on_stream_destroy(void *vctx, uint32_t stream_id) {
    sec_stream_cb_ctx_t *ctx = (sec_stream_cb_ctx_t *)vctx;
    if (ctx->destroy_count < 16u) {
        ctx->destroyed_ids[ctx->destroy_count++] = stream_id;
    }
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

    /* L-08: Codec backend mapping & PAL_FROM_CACHE returns UNSUPPORTED */
    SEC_ASSERT(rs_codec_preferred_backend(RS_CODEC_LZ4) == RS_CODEC_BACKEND_BUILTIN_SW);
    SEC_ASSERT(rs_codec_preferred_backend(RS_CODEC_H265) == RS_CODEC_BACKEND_WIN_MF);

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

    /* M-11: rs_quic_u2s negative residual (sym=1 -> -1) keeps model state aligned */
    uint8_t qneg[24] = { 0 };
    qneg[0] = 'Q'; qneg[1] = 'U'; qneg[2] = 'I'; qneg[3] = 'C';
    rs_put_u32_le(qneg + 8, 1u);  /* GRAY */
    rs_put_u32_le(qneg + 12, 4u); /* width = 4 */
    rs_put_u32_le(qneg + 16, 1u); /* height = 1 */
    rs_put_u32_le(qneg + 20, 0x2005e000u);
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
    rs_put_u32_le(malpha + 24, 0u); /* src_bitmap_off == 0 */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = malpha, .size = 44u }) == PROVEN_ERR_INVALID_FORMAT);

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

    uint8_t sc_msg[56] = { 0 };
    rs_put_u32_le(sc_msg + 0, 0u);
    rs_put_u32_le(sc_msg + 4, 77u);
    rs_put_u32_le(sc_msg + 12, RS_SPICE_VIDEO_CODEC_H264);
    rs_put_u32_le(sc_msg + 24, 64u);
    rs_put_u32_le(sc_msg + 28, 64u);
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

    /* L-06: JPEG_ALPHA field order (jflags, jpeg_size, data_size) + bottom-up LZ alpha via ALPHA_BLEND */
    uint8_t jalpha[128] = { 0 };
    rs_put_u32_le(jalpha + 0, 0u);
    sec_put_rect(jalpha + 4, 0, 0, 2, 2);
    jalpha[20] = RS_SPICE_CLIP_NONE;
    rs_put_u16_le(jalpha + 21, 0u);   /* alpha_flags */
    jalpha[23] = 255u;                /* global_alpha */
    rs_put_u32_le(jalpha + 24, 44u);  /* src_bitmap_off = 44 */
    sec_put_rect(jalpha + 28, 0, 0, 2, 2);
    uint8_t *desc = jalpha + 44u;
    rs_put_u64_le(desc + 0, 42u); /* id = 42 */
    desc[8] = RS_SPICE_IMAGE_TYPE_JPEG_ALPHA;
    desc[9] = RS_SPICE_IMAGE_FLAG_CACHE_ME;
    rs_put_u32_le(desc + 10, 2u);
    rs_put_u32_le(desc + 14, 2u);
    uint8_t *jp = desc + 18u;
    jp[0] = 0u; /* top_down = false -> alpha flipped */
    rs_put_u32_le(jp + 1, 2u); /* jpeg_size */
    rs_put_u32_le(jp + 5, 2u + 5u); /* data_size */
    jp[9] = 0xffu; jp[10] = 0xd8u; /* dummy jpeg bytes */
    jp[11] = 3u; /* LZ literal 4 alpha bytes */
    jp[12] = 0x11u; jp[13] = 0x22u; jp[14] = 0x33u; jp[15] = 0x44u;
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha, .size = 44u + 18u + 16u }) == PROVEN_OK);
    const rs_surface_t *prim = rs_display_primary(&st);
    SEC_ASSERT(prim != nullptr);
    /* Green channel is 0x55 (85): row0 alphas {0x33=51, 0x44=68}, row1 alphas {0x11=17, 0x22=34} */
    SEC_ASSERT(prim->pixels[1] == (uint8_t)((0x55u * 0x33u) / 255u) &&
               prim->pixels[5] == (uint8_t)((0x55u * 0x44u) / 255u));
    SEC_ASSERT(prim->pixels[(8u * 1u + 0u) * 4u + 1u] == (uint8_t)((0x55u * 0x11u) / 255u) &&
               prim->pixels[(8u * 1u + 1u) * 4u + 1u] == (uint8_t)((0x55u * 0x22u) / 255u));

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
        (proven_mem_view_t){ .ptr = jalpha, .size = 44u + 18u }) == PROVEN_OK);
    SEC_ASSERT(st.stats.img_cache_hits == 1u);

    inv[2] = 1u; /* pixmap */
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_INVAL_LIST,
        (proven_mem_view_t){ .ptr = inv, .size = sizeof(inv) }) == PROVEN_OK);
    SEC_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = jalpha, .size = 44u + 18u }) == PROVEN_ERR_NOT_FOUND);

    rs_display_destroy(&st);
    SEC_ASSERT(sctx.destroy_all_count == 2u);
    return 0;
}

static int test_r2_vdagent_inputs_cursor(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* M-15: Interleaved VDP_CLIENT_PORT and VDP_SERVER_PORT partial chunks */
    rs_vdagent_rx_t rx;
    rs_vdagent_rx_init(&rx, alloc, 4096u);
    uint8_t pkt[256] = { 0 };
    size_t off = 0u;
    /* Port 1 partial 10B of msg header (type=4, size=2) */
    rs_put_u32_le(pkt + off, RS_VDP_CLIENT_PORT); off += 4u;
    rs_put_u32_le(pkt + off, 10u); off += 4u;
    rs_put_u32_le(pkt + off, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(pkt + off + 4, RS_VD_AGENT_CLIPBOARD);
    off += 10u;
    /* Port 2 complete 21B message (type=7, size=1, payload=0xAA) */
    rs_put_u32_le(pkt + off, RS_VDP_SERVER_PORT); off += 4u;
    rs_put_u32_le(pkt + off, 21u); off += 4u;
    rs_put_u32_le(pkt + off, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(pkt + off + 4, RS_VD_AGENT_CLIPBOARD_GRAB);
    rs_put_u64_le(pkt + off + 8, 0u);
    rs_put_u32_le(pkt + off + 16, 1u);
    pkt[off + 20] = 0xAAu;
    off += 21u;
    /* Port 1 remaining 12B (10B hdr tail + 2B payload 0xBB,0xCC) */
    rs_put_u32_le(pkt + off, RS_VDP_CLIENT_PORT); off += 4u;
    rs_put_u32_le(pkt + off, 12u); off += 4u;
    rs_put_u32_le(pkt + off + 6, 2u);
    pkt[off + 10] = 0xBBu;
    pkt[off + 11] = 0xCCu;
    off += 12u;

    sec_vd_cb_ctx_t vdctx = { 0 };
    SEC_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = pkt, .size = off },
        sec_on_vd_msg, &vdctx) == PROVEN_OK);
    SEC_ASSERT(vdctx.count == 2u);
    SEC_ASSERT(vdctx.types[0] == RS_VD_AGENT_CLIPBOARD_GRAB && vdctx.sizes[0] == 1u && vdctx.first_byte[0] == 0xAAu);
    SEC_ASSERT(vdctx.types[1] == RS_VD_AGENT_CLIPBOARD && vdctx.sizes[1] == 2u && vdctx.first_byte[1] == 0xBBu);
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

    /* L-04: CURSOR_SET hot_x >= w leaves st->x/y/visible unchanged */
    rs_cursor_state_t cst;
    rs_cursor_init(&cst, alloc);
    cst.x = 123;
    cst.y = 456;
    cst.visible = false;
    uint8_t bad_cur[24 + 16] = { 0 };
    rs_put_u16_le(bad_cur + 0, 99u);
    rs_put_u16_le(bad_cur + 2, 88u);
    bad_cur[4] = 1u;
    rs_put_u16_le(bad_cur + 5, 0u);
    bad_cur[15] = RS_SPICE_CURSOR_TYPE_ALPHA;
    rs_put_u16_le(bad_cur + 16, 2u); /* w = 2 */
    rs_put_u16_le(bad_cur + 18, 2u); /* h = 2 */
    rs_put_u16_le(bad_cur + 20, 2u); /* hot_x = 2 >= w (invalid) */
    rs_put_u16_le(bad_cur + 22, 0u);
    SEC_ASSERT(rs_cursor_handle_msg(
        &cst, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = bad_cur, .size = sizeof(bad_cur) }) == PROVEN_ERR_INVALID_FORMAT);
    SEC_ASSERT(cst.x == 123 && cst.y == 456 && !cst.visible);
    rs_cursor_destroy(&cst);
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

    return 0;
}

int test_security_run_all(void) {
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
    printf("rubraspice test_security: all RFC-0002 adversarial tests passed\n");
    return 0;
}
