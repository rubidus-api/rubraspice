/* SPDX-License-Identifier: MIT */
#include "test_p2.h"

#include "rs_display.h"
#include "rs_img_decoders.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P2_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static void put_u32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static void put_rect(uint8_t *p, int32_t top, int32_t left, int32_t bottom, int32_t right) {
    rs_put_i32_le(p + 0, top);
    rs_put_i32_le(p + 4, left);
    rs_put_i32_le(p + 8, bottom);
    rs_put_i32_le(p + 12, right);
}

static int test_surface_lifecycle_and_fills(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);

    /* Oversized surface must be rejected */
    uint8_t sc_bad[20];
    rs_put_u32_le(sc_bad + 0, 0u);
    rs_put_u32_le(sc_bad + 4, 2048u);
    rs_put_u32_le(sc_bad + 8, 2048u);
    rs_put_u32_le(sc_bad + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc_bad + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc_bad, .size = sizeof(sc_bad) }) == PROVEN_ERR_OVERFLOW);
    P2_ASSERT(rs_display_primary(&st) == nullptr);

    /* Create valid 8x6 primary surface */
    uint8_t sc_ok[20];
    rs_put_u32_le(sc_ok + 0, 0u);
    rs_put_u32_le(sc_ok + 4, 8u);
    rs_put_u32_le(sc_ok + 8, 6u);
    rs_put_u32_le(sc_ok + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc_ok + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc_ok, .size = sizeof(sc_ok) }) == PROVEN_OK);
    P2_ASSERT(st.primary_generation == 1u);
    const rs_surface_t *prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr && prim->width == 8u && prim->height == 6u);

    /* DRAW_FILL with solid color 0x00112233 at [1,2,4,6) */
    uint8_t fill_msg[20 + 1 + 1 + 4 + 2 + 13];
    memset(fill_msg, 0, sizeof(fill_msg));
    rs_put_u32_le(fill_msg + 0, 0u);
    put_rect(fill_msg + 4, 1, 2, 4, 6);
    fill_msg[20] = RS_SPICE_CLIP_NONE;
    fill_msg[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(fill_msg + 22, 0x00112233u);
    rs_put_u16_le(fill_msg + 26, RS_SPICE_ROPD_OP_PUT);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = fill_msg, .size = sizeof(fill_msg) }) == PROVEN_OK);

    /* Pixel (3,2) should be 0xff112233, pixel (0,0) still 0 */
    P2_ASSERT(rs_get_u32_le(prim->pixels + (2u * 8u + 3u) * 4u) == 0xff112233u);
    P2_ASSERT(rs_get_u32_le(prim->pixels) == 0u);

    /* DRAW_WHITENESS on [0,0,1,2) */
    uint8_t white_msg[20 + 1 + 13];
    memset(white_msg, 0, sizeof(white_msg));
    rs_put_u32_le(white_msg + 0, 0u);
    put_rect(white_msg + 4, 0, 0, 1, 2);
    white_msg[20] = RS_SPICE_CLIP_NONE;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS,
        (proven_mem_view_t){ .ptr = white_msg, .size = sizeof(white_msg) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels) == 0xffffffffu);

    /* COPY_BITS from (0,0) to (4,4) size 2x1 */
    uint8_t cb_msg[20 + 1 + 8];
    memset(cb_msg, 0, sizeof(cb_msg));
    rs_put_u32_le(cb_msg + 0, 0u);
    put_rect(cb_msg + 4, 4, 4, 5, 6);
    cb_msg[20] = RS_SPICE_CLIP_NONE;
    rs_put_i32_le(cb_msg + 21, 0);
    rs_put_i32_le(cb_msg + 25, 0);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb_msg, .size = sizeof(cb_msg) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (4u * 8u + 4u) * 4u) == 0xffffffffu);

    /* SURFACE_DESTROY bumps generation */
    uint8_t sd_msg[4];
    rs_put_u32_le(sd_msg, 0u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY,
        (proven_mem_view_t){ .ptr = sd_msg, .size = sizeof(sd_msg) }) == PROVEN_OK);
    P2_ASSERT(st.primary_generation == 2u);
    P2_ASSERT(rs_display_primary(&st) == nullptr);

    rs_display_destroy(&st);
    return 0;
}

static int test_draw_copy_bitmap_cache_and_clip(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);

    uint8_t sc[20];
    rs_put_u32_le(sc + 0, 0u);
    rs_put_u32_le(sc + 4, 4u);
    rs_put_u32_le(sc + 8, 4u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);

    /*
     * Build DRAW_COPY with Clip RECTS ([1,1,3,3)) + bottom-up 24-bit 2x2 BITMAP + CACHE_ME.
     * Header before src_bitmap: 20 + (1 + 4 clip_off) + 4(src_bmp) + 16(src_area) + 2(rop) + 1 + 13 = 61.
     */
    uint8_t msg[256];
    memset(msg, 0, sizeof(msg));
    rs_put_u32_le(msg + 0, 0u);
    put_rect(msg + 4, 0, 0, 2, 2);
    msg[20] = RS_SPICE_CLIP_RECTS;
    uint32_t clip_off = 61u;
    uint32_t img_off = 61u + 20u; /* 1 rect = 4 + 16 = 20 bytes */
    uint32_t pix_off = img_off + 18u + 14u + 4u + 4u; /* img_desc(18)+bmp(14)+pal(4)+data_off(4) = 40 */
    rs_put_u32_le(msg + 21, clip_off);
    rs_put_u32_le(msg + 25, img_off);
    put_rect(msg + 29, 0, 0, 2, 2);
    rs_put_u16_le(msg + 45, RS_SPICE_ROPD_OP_PUT);

    /* ClipRects: 1 rect [1,1,2,2) */
    rs_put_u32_le(msg + clip_off, 1u);
    put_rect(msg + clip_off + 4u, 1, 1, 2, 2);

    /* SpiceImageDescriptor: id=42, BITMAP, CACHE_ME, 2x2 */
    rs_put_u64_le(msg + img_off + 0, 42u);
    msg[img_off + 8] = RS_SPICE_IMAGE_TYPE_BITMAP;
    msg[img_off + 9] = RS_SPICE_IMAGE_FLAG_CACHE_ME;
    rs_put_u32_le(msg + img_off + 10, 2u);
    rs_put_u32_le(msg + img_off + 14, 2u);

    /* SpiceBitmap: 24BIT, bottom-up (flags=0), 2x2, stride=8 (padded), pal=0, data_off=pix_off */
    size_t boff = img_off + 18u;
    msg[boff + 0] = RS_SPICE_BITMAP_FMT_24BIT;
    msg[boff + 1] = 0u; /* bottom-up */
    rs_put_u32_le(msg + boff + 2, 2u);
    rs_put_u32_le(msg + boff + 6, 2u);
    rs_put_u32_le(msg + boff + 10, 8u);
    rs_put_u32_le(msg + boff + 14, 0u);
    rs_put_u32_le(msg + boff + 18, pix_off);

    /* Bottom row (dst y=1): pixel (0,1)=blue, pixel (1,1)=green (0x00, 0xff, 0x00) */
    msg[pix_off + 0] = 0xffu; msg[pix_off + 1] = 0x00u; msg[pix_off + 2] = 0x00u;
    msg[pix_off + 3] = 0x11u; msg[pix_off + 4] = 0x22u; msg[pix_off + 5] = 0x33u;
    /* Top row (dst y=0) */
    msg[pix_off + 8] = 0xaau; msg[pix_off + 9] = 0xbbu; msg[pix_off + 10] = 0xccu;
    msg[pix_off + 11] = 0xddu; msg[pix_off + 12] = 0xeeu; msg[pix_off + 13] = 0xffu;

    size_t msg_len = pix_off + 16u;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = msg, .size = msg_len }) == PROVEN_OK);

    const rs_surface_t *prim = rs_display_primary(&st);
    /* Only (1,1) was inside clip [1,1,2,2)! */
    P2_ASSERT(rs_get_u32_le(prim->pixels + 0) == 0u);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (1u * 4u + 1u) * 4u) == 0xff332211u);

    /* Now fetch id=42 FROM_CACHE and blit to (2,2)-(4,4) with CLIP_NONE */
    uint8_t msg2[96];
    memset(msg2, 0, sizeof(msg2));
    rs_put_u32_le(msg2 + 0, 0u);
    put_rect(msg2 + 4, 2, 2, 4, 4);
    msg2[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(msg2 + 21, 57u);
    put_rect(msg2 + 25, 0, 0, 2, 2);
    rs_put_u16_le(msg2 + 41, RS_SPICE_ROPD_OP_PUT);
    rs_put_u64_le(msg2 + 57, 42u);
    msg2[57 + 8] = RS_SPICE_IMAGE_TYPE_FROM_CACHE;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = msg2, .size = 57u + 18u }) == PROVEN_OK);
    P2_ASSERT(st.stats.img_cache_hits == 1u);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (2u * 4u + 2u) * 4u) == 0xffccbbaau);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (3u * 4u + 3u) * 4u) == 0xff332211u);

    /* INVAL_ALL_PIXMAPS clears cache so FROM_CACHE returns NOT_FOUND */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_INVAL_ALL_PIXMAPS,
        (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = msg2, .size = 57u + 18u }) == PROVEN_ERR_NOT_FOUND);

    rs_display_destroy(&st);
    return 0;
}

static int test_lz_lz4_and_quic_bounds(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* Synthetic LZ_RGB 4x1 top-down: 2 literal pixels + 2-pixel match (ofs=2) */
    uint8_t lz_msg[128];
    memset(lz_msg, 0, sizeof(lz_msg));
    size_t blob_len = 28u + 1u + 6u + 2u; /* hdr(28) + lit_ctrl(1) + 2px(6) + match(2) */
    rs_put_u32_le(lz_msg + 0, (uint32_t)blob_len);
    uint8_t *b = lz_msg + 4u;
    rs_put_u32_le(b + 0, 0x4c5a2020u); /* wire "  ZL" (encode_32("LZ  ")) */
    put_u32_be(b + 4, 0x00010001u); /* v1.1 */
    put_u32_be(b + 8, 8u);          /* RGB32 */
    put_u32_be(b + 12, 4u);         /* width */
    put_u32_be(b + 16, 1u);         /* height */
    put_u32_be(b + 20, 16u);        /* stride */
    put_u32_be(b + 24, 1u);         /* top_down */
    b[28] = 1u;                     /* literal run of 2 pixels */
    b[29] = 0x10u; b[30] = 0x20u; b[31] = 0x30u;
    b[32] = 0x40u; b[33] = 0x50u; b[34] = 0x60u;
    b[35] = (uint8_t)(2u << 5);     /* RGB32 match len = 2 pixels, ofs_hi = 0 */
    b[36] = 1u;                     /* ofs = 1 + 1 = 2 */

    uint8_t out_px[16] = { 0 };
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 1u,
        (proven_mem_view_t){ .ptr = lz_msg, .size = 4u + blob_len }, 0u,
        4u, 1u, nullptr, out_px, sizeof(out_px)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_px + 0) == 0xff302010u);
    P2_ASSERT(rs_get_u32_le(out_px + 4) == 0xff605040u);
    P2_ASSERT(rs_get_u32_le(out_px + 8) == 0xff302010u);
    P2_ASSERT(rs_get_u32_le(out_px + 12) == 0xff605040u);

    /* Truncated LZ stream rejected */
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 1u,
        (proven_mem_view_t){ .ptr = lz_msg, .size = 4u + blob_len - 1u }, 0u,
        4u, 1u, nullptr, out_px, sizeof(out_px)) == PROVEN_ERR_INVALID_FORMAT);

    /* Synthetic LZ_RGB 8201x1 testing len==7 extra byte and ofs==0x1fff 16-bit BE ext distance */
    {
        size_t w_ext = 8201u;
        size_t big_cap = 4u + 28u + 8193u * 3u + 300u + 16u;
        proven_result_mem_mut_t bm = alloc.alloc_fn(alloc.ctx, big_cap, 1u);
        P2_ASSERT(proven_is_ok(bm.err));
        uint8_t *big = bm.value.ptr;
        memset(big, 0, big_cap);
        size_t p = 28u;
        /* Emit 8192 + 1 literal pixels (each chunk <= 32 px), where pixel 0 is 0xaa,0xbb,0xcc */
        size_t remain = 8193u;
        for (size_t done = 0; remain > 0u; ) {
            size_t run = remain > 32u ? 32u : remain;
            big[4u + p++] = (uint8_t)(run - 1u);
            for (size_t i = 0; i < run; ++i) {
                big[4u + p++] = (done == 0u && i == 0u) ? 0xaau : 0x11u;
                big[4u + p++] = (done == 0u && i == 0u) ? 0xbbu : 0x22u;
                big[4u + p++] = (done == 0u && i == 0u) ? 0xccu : 0x33u;
            }
            done += run;
            remain -= run;
        }
        /* Match of length 8 (ctrl>>5 == 7, extra=1) copying from ofs_raw = 0x1fff + 0 = 8191 -> real_ofs = 8192 -> pixel index 1! Wait: at px=8193, ofs = 8193 -> ext=1 */
        big[4u + p++] = (uint8_t)((7u << 5) | 31u);
        big[4u + p++] = 1u;    /* len = 7 + 1 = 8 pixels */
        big[4u + p++] = 255u;  /* ofs_lo = 255 -> ofs = 0x1fff */
        big[4u + p++] = 0u;    /* ext_be hi = 0 */
        big[4u + p++] = 1u;    /* ext_be lo = 1 -> ofs = 0x1fff + 1 + 1 = 8193 (points to pixel 0!) */
        rs_put_u32_le(big + 0, (uint32_t)p);
        uint8_t *hb = big + 4u;
        rs_put_u32_le(hb + 0, 0x4c5a2020u);
        put_u32_be(hb + 4, 0x00010001u);
        put_u32_be(hb + 8, 8u);
        put_u32_be(hb + 12, (uint32_t)w_ext);
        put_u32_be(hb + 16, 1u);
        put_u32_be(hb + 20, (uint32_t)(w_ext * 4u));
        put_u32_be(hb + 24, 1u);
        proven_result_mem_mut_t om = alloc.alloc_fn(alloc.ctx, w_ext * 4u, 4u);
        P2_ASSERT(proven_is_ok(om.err));
        P2_ASSERT(rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 2u,
            (proven_mem_view_t){ .ptr = big, .size = 4u + p }, 0u,
            (uint32_t)w_ext, 1u, nullptr, om.value.ptr, w_ext * 4u) == PROVEN_OK);
        P2_ASSERT(rs_get_u32_le(om.value.ptr + 8193u * 4u) == 0xffccbbaau);
        alloc.free_fn(alloc.ctx, om.value.ptr);
        alloc.free_fn(alloc.ctx, big);
    }

    /* Synthetic LZ4 2x1 top-down (8 bytes uncompressed: 2 literal pixels via 1 block) */
    uint8_t lz4_payload[1 + 4 + 1 + 8] = {
        1u, /* top_down */
        0u, 0u, 0u, 9u, /* block_size = 9 BE */
        0x80u, /* 8 literal bytes, no match */
        0x01u, 0x02u, 0x03u, 0xffu,
        0x04u, 0x05u, 0x06u, 0xffu,
    };
    uint8_t out_lz4[8] = { 0 };
    P2_ASSERT(rs_decode_lz4(
        alloc,
        (proven_mem_view_t){ .ptr = lz4_payload, .size = sizeof(lz4_payload) },
        2u, 1u, out_lz4, sizeof(out_lz4)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_lz4 + 0) == 0xff030201u);
    P2_ASSERT(rs_get_u32_le(out_lz4 + 4) == 0xff060504u);

    /* Malformed QUIC header and all-zero QUIC bitstream rejected cleanly (no UB shift) */
    uint8_t bad_quic[24] = { 'B', 'A', 'D', '!' };
    P2_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = bad_quic, .size = sizeof(bad_quic) },
        2u, 1u, out_lz4, sizeof(out_lz4)) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t zero_quic[32] = { 0 };
    rs_put_u32_le(zero_quic + 0, 0x43495551u); /* "QUIC" */
    rs_put_u32_le(zero_quic + 4, 0u);
    rs_put_u32_le(zero_quic + 8, 4u);          /* RGB32 */
    rs_put_u32_le(zero_quic + 12, 2u);
    rs_put_u32_le(zero_quic + 16, 1u);
    P2_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = zero_quic, .size = sizeof(zero_quic) },
        2u, 1u, out_lz4, sizeof(out_lz4)) == PROVEN_ERR_INVALID_FORMAT);

    return 0;
}

static int test_display_mode_msg_list_transparent_and_lz_rgba(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);

    /* 1. DISPLAY_MODE creates primary surface 0 with 32bpp */
    uint8_t mode_msg[12];
    rs_put_u32_le(mode_msg + 0, 4u);
    rs_put_u32_le(mode_msg + 4, 2u);
    rs_put_u32_le(mode_msg + 8, 32u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_MODE,
        (proven_mem_view_t){ .ptr = mode_msg, .size = sizeof(mode_msg) }) == PROVEN_OK);
    const rs_surface_t *prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr && prim->width == 4u && prim->height == 2u);

    /* 2. 16-bit surface (FMT_16_565 = 80) accepted */
    uint8_t sc16[20];
    rs_put_u32_le(sc16 + 0, 1u);
    rs_put_u32_le(sc16 + 4, 4u);
    rs_put_u32_le(sc16 + 8, 2u);
    rs_put_u32_le(sc16 + 12, RS_SPICE_SURFACE_FMT_16_565);
    rs_put_u32_le(sc16 + 16, 0u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc16, .size = sizeof(sc16) }) == PROVEN_OK);
    P2_ASSERT(rs_display_find_surface(&st, 1u) != nullptr);

    /* 3. RS_SPICE_MSG_LIST containing SURFACE_CREATE(0, 4x2) + DRAW_FILL(0x00102030) + MARK */
    uint8_t sc0[20];
    rs_put_u32_le(sc0 + 0, 0u);
    rs_put_u32_le(sc0 + 4, 4u);
    rs_put_u32_le(sc0 + 8, 2u);
    rs_put_u32_le(sc0 + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc0 + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);

    uint8_t fill_msg[20 + 1 + 1 + 4 + 2 + 13];
    memset(fill_msg, 0, sizeof(fill_msg));
    rs_put_u32_le(fill_msg + 0, 0u);
    put_rect(fill_msg + 4, 0, 0, 2, 4);
    fill_msg[20] = RS_SPICE_CLIP_NONE;
    fill_msg[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(fill_msg + 22, 0x00102030u);
    rs_put_u16_le(fill_msg + 26, RS_SPICE_ROPD_OP_PUT);

    uint8_t list_msg[2 + 12 + (6 + 20) + (6 + sizeof(fill_msg)) + 6];
    memset(list_msg, 0, sizeof(list_msg));
    rs_put_u16_le(list_msg + 0, 3u);
    size_t off0 = 14u;
    size_t off1 = off0 + 26u;
    size_t off2 = off1 + 6u + sizeof(fill_msg);
    rs_put_u32_le(list_msg + 2, (uint32_t)off0);
    rs_put_u32_le(list_msg + 6, (uint32_t)off1);
    rs_put_u32_le(list_msg + 10, (uint32_t)off2);
    rs_put_u16_le(list_msg + off0, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE);
    rs_put_u32_le(list_msg + off0 + 2, 20u);
    memcpy(list_msg + off0 + 6, sc0, 20u);
    rs_put_u16_le(list_msg + off1, RS_SPICE_MSG_DISPLAY_DRAW_FILL);
    rs_put_u32_le(list_msg + off1 + 2, (uint32_t)sizeof(fill_msg));
    memcpy(list_msg + off1 + 6, fill_msg, sizeof(fill_msg));
    rs_put_u16_le(list_msg + off2, RS_SPICE_MSG_DISPLAY_MARK);
    rs_put_u32_le(list_msg + off2 + 2, 0u);

    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_LIST,
        (proven_mem_view_t){ .ptr = list_msg, .size = sizeof(list_msg) }) == PROVEN_OK);
    P2_ASSERT(st.marked == true);
    prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr && rs_get_u32_le(prim->pixels) == 0xff102030u);

    /* 4. DRAW_TRANSPARENT: 2x1 bitmap [0x00ff00ff (colorkey), 0x00abcdef (opaque)] */
    uint8_t tmsg[20 + 1 + 28 + 18 + 22 + 8];
    memset(tmsg, 0, sizeof(tmsg));
    rs_put_u32_le(tmsg + 0, 0u);
    put_rect(tmsg + 4, 0, 0, 1, 2);
    tmsg[20] = RS_SPICE_CLIP_NONE;
    uint32_t t_img_off = 21u + 28u;
    rs_put_u32_le(tmsg + 21u + 0u, t_img_off);
    put_rect(tmsg + 21u + 4u, 0, 0, 1, 2);
    rs_put_u32_le(tmsg + 21u + 24u, 0x00ff00ffu); /* true_color colorkey */
    rs_put_u64_le(tmsg + t_img_off, 99u);
    tmsg[t_img_off + 8u] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(tmsg + t_img_off + 10u, 2u);
    rs_put_u32_le(tmsg + t_img_off + 14u, 1u);
    uint32_t tbmp = t_img_off + 18u;
    tmsg[tbmp + 0u] = RS_SPICE_BITMAP_FMT_32BIT;
    tmsg[tbmp + 1u] = RS_SPICE_BITMAP_FLAG_TOP_DOWN;
    rs_put_u32_le(tmsg + tbmp + 2u, 2u);
    rs_put_u32_le(tmsg + tbmp + 6u, 1u);
    rs_put_u32_le(tmsg + tbmp + 10u, 8u);
    uint32_t tpix = tbmp + 22u;
    rs_put_u32_le(tmsg + tpix + 0u, 0x00ff00ffu); /* skipped -> stays 0xff102030 */
    rs_put_u32_le(tmsg + tpix + 4u, 0x00abcdefu); /* copied -> becomes 0xffabcdef */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_TRANSPARENT,
        (proven_mem_view_t){ .ptr = tmsg, .size = sizeof(tmsg) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 0u) == 0xff102030u);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 4u) == 0xffabcdefu);

    /* 5. LZ_RGBA (lz_type = 9): 2x1 RGB32 stream + A8 alpha stream [0x40, 0x80] */
    uint8_t rgba_msg[4 + 28 + 7 + 3];
    uint8_t *hb = rgba_msg + 4;
    rs_put_u32_le(hb + 0, 0x4c5a2020u);
    put_u32_be(hb + 4, 0x00010001u);
    put_u32_be(hb + 8, 9u); /* RS_LZ_TYPE_RGBA */
    put_u32_be(hb + 12, 2u);
    put_u32_be(hb + 16, 1u);
    put_u32_be(hb + 20, 8u);
    put_u32_be(hb + 24, 1u); /* top_down */
    /* RGB stream: ctrl=1 (2 BGR literals) */
    hb[28] = 1u;
    hb[29] = 0x10u; hb[30] = 0x20u; hb[31] = 0x30u;
    hb[32] = 0x40u; hb[33] = 0x50u; hb[34] = 0x60u;
    /* A8 alpha stream: ctrl=1 (2 alpha bytes) */
    hb[35] = 1u;
    hb[36] = 0x40u;
    hb[37] = 0x80u;
    rs_put_u32_le(rgba_msg + 0, 28u + 7u + 3u);
    uint8_t out_rgba[8] = { 0 };
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 3u,
        (proven_mem_view_t){ .ptr = rgba_msg, .size = sizeof(rgba_msg) }, 0u,
        2u, 1u, nullptr, out_rgba, sizeof(out_rgba)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_rgba + 0) == 0x40302010u);
    P2_ASSERT(rs_get_u32_le(out_rgba + 4) == 0x80605040u);

    rs_display_destroy(&st);
    return 0;
}

int test_p2_run_all(void) {
    if (test_surface_lifecycle_and_fills() != 0) return 1;
    if (test_draw_copy_bitmap_cache_and_clip() != 0) return 1;
    if (test_lz_lz4_and_quic_bounds() != 0) return 1;
    if (test_display_mode_msg_list_transparent_and_lz_rgba() != 0) return 1;
    printf("rubraspice test_p2: all Display and decoder unit tests passed\n");
    return 0;
}

static int parse_env_file_p2(
    char *host, size_t host_cap,
    uint16_t *out_port,
    char *pw, size_t pw_cap) {
    FILE *f = fopen("secrets/spice-test.env", "rb");
    if (!f) return 1;
    host[0] = '\0';
    pw[0] = '\0';
    *out_port = 0;

    char line[256];
    while (fgets(line, (int)sizeof(line), f) != nullptr) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (strncmp(line, "SPICE_HOST=", 11) == 0) {
            size_t vlen = strlen(line + 11);
            if (vlen >= host_cap) { fclose(f); return 1; }
            memcpy(host, line + 11, vlen + 1u);
        } else if (strncmp(line, "SPICE_PORT=", 11) == 0) {
            long p = strtol(line + 11, nullptr, 10);
            if (p > 0 && p <= 65535) *out_port = (uint16_t)p;
        } else if (strncmp(line, "SPICE_PASSWORD=", 15) == 0) {
            size_t vlen = strlen(line + 15);
            if (vlen >= pw_cap) { fclose(f); return 1; }
            memcpy(pw, line + 15, vlen + 1u);
        }
    }
    fclose(f);
    return (host[0] != '\0' && *out_port != 0 && pw[0] != '\0') ? 0 : 1;
}

int test_p2_run_live(void) {
    char host[128];
    char pw[128];
    uint16_t port = 0;
    if (parse_env_file_p2(host, sizeof(host), &port, pw, sizeof(pw)) != 0) {
        fprintf(stderr, "live-p2: failed to read secrets/spice-test.env\n");
        return 1;
    }

    proven_allocator_t alloc = proven_heap_allocator();
    rs_spice_channel_t main_ch = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    rs_spice_connect_options_t opt_main = {
        .host = proven_u8str_view_from_cstr(host),
        .port = port,
        .password = proven_u8str_view_from_cstr(pw),
        .connection_id = 0,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0,
        .timeout_ms = 5000,
        .use_tls = false,
        .allow_insecure_plaintext = true,
    };
    P2_ASSERT(rs_spice_channel_connect(alloc, &opt_main, &main_ch, &lerr) == PROVEN_OK);

    rs_spice_main_init_t minit = { 0 };
    proven_net_deadline_t main_dl = proven_net_deadline_in(5000);
    for (int step = 0; step < 16; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        P2_ASSERT(rs_spice_channel_read_msg(&main_ch, alloc, main_dl, &hdr, &body) == PROVEN_OK);
        bool handled = false;
        P2_ASSERT(rs_spice_channel_handle_common(
            &main_ch, &hdr, proven_mem_view_from_owned(body), main_dl, &handled) == PROVEN_OK);
        if (!handled && hdr.type == RS_SPICE_MSG_MAIN_INIT) {
            P2_ASSERT(rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit) == PROVEN_OK);
            if (body.size > 0) alloc.free_fn(alloc.ctx, body.ptr);
            break;
        }
        if (body.size > 0) alloc.free_fn(alloc.ctx, body.ptr);
    }
    P2_ASSERT(minit.session_id != 0u);

    rs_spice_channel_t disp_ch = { 0 };
    rs_spice_connect_options_t opt_disp = opt_main;
    opt_disp.connection_id = minit.session_id;
    opt_disp.channel_type = RS_SPICE_CH_DISPLAY;
    opt_disp.channel_id = 0;
    opt_disp.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_LZ4_COMPRESSION)
                          | (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION);
    P2_ASSERT(rs_spice_channel_connect(alloc, &opt_disp, &disp_ch, &lerr) == PROVEN_OK);
    printf("live-p2 display channel_caps=0x%x\n", disp_ch.channel_caps);

    proven_net_deadline_t disp_dl = proven_net_deadline_in(4000);
    if ((disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        P2_ASSERT(rs_spice_display_send_preferred_compression(
            &disp_ch, RS_SPICE_IMAGE_COMPRESSION_LZ, disp_dl) == PROVEN_OK);
    }
    P2_ASSERT(rs_spice_display_send_init(&disp_ch, 0, 16 * 1024 * 1024, 0, 8 * 1024 * 1024, disp_dl) == PROVEN_OK);

    rs_display_state_t disp;
    rs_display_init(&disp, alloc, 64u * 1024u * 1024u);

    for (int step = 0; step < 128 && !disp.marked; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_read_msg(&disp_ch, alloc, disp_dl, &hdr, &body);
        if (err == PROVEN_ERR_TIMEOUT) break;
        P2_ASSERT(proven_is_ok(err));
        bool handled = false;
        P2_ASSERT(rs_spice_channel_handle_common(
            &disp_ch, &hdr, proven_mem_view_from_owned(body), disp_dl, &handled) == PROVEN_OK);
        if (!handled) {
            err = rs_display_handle_msg(&disp, hdr.type, proven_mem_view_from_owned(body));
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-p2 display error=%d on msg_type=%u size=%u head=",
                        (int)err, (unsigned)hdr.type, (unsigned)hdr.size);
                size_t dump_n = body.size < 64u ? body.size : 64u;
                for (size_t di = 0; di < dump_n; ++di) {
                    fprintf(stderr, "%02x", body.ptr[di]);
                }
                fprintf(stderr, "\n");
                if (body.size > 0) alloc.free_fn(alloc.ctx, body.ptr);
                rs_display_destroy(&disp);
                rs_spice_channel_close(&disp_ch);
                rs_spice_channel_close(&main_ch);
                return 1;
            }
        }
        if (body.size > 0) alloc.free_fn(alloc.ctx, body.ptr);
    }

    const rs_surface_t *prim = rs_display_primary(&disp);
    P2_ASSERT(prim != nullptr && prim->pixels != nullptr);

    size_t total_px = (size_t)prim->width * (size_t)prim->height;
    size_t non_black = 0;
    uint32_t fnv = 2166136261u;
    for (size_t i = 0; i < total_px; ++i) {
        uint32_t px = rs_get_u32_le(prim->pixels + i * 4u) & 0x00ffffffu;
        if (px != 0u) ++non_black;
        fnv ^= px;
        fnv *= 16777619u;
    }

    printf("live-p2 primary=%ux%u marked=%d msgs=%llu draw_copy=%llu quic=%llu lz=%llu glz=%llu bmp=%llu unhandled=%llu non_black=%zu/%zu fnv=0x%08x\n",
           prim->width, prim->height, disp.marked ? 1 : 0,
           (unsigned long long)disp.stats.msgs_total,
           (unsigned long long)disp.stats.draw_copy,
           (unsigned long long)disp.stats.img_quic,
           (unsigned long long)disp.stats.img_lz,
           (unsigned long long)disp.stats.img_glz,
           (unsigned long long)disp.stats.img_bitmap,
           (unsigned long long)disp.stats.unhandled_msgs,
           non_black, total_px, fnv);

    FILE *ppm = fopen("/tmp/rubraspice_first_frame.ppm", "wb");
    if (ppm != nullptr) {
        fprintf(ppm, "P6\n%u %u\n255\n", prim->width, prim->height);
        for (size_t i = 0; i < total_px; ++i) {
            const uint8_t *px = prim->pixels + i * 4u;
            uint8_t rgb[3] = { px[2], px[1], px[0] };
            fwrite(rgb, 1, 3, ppm);
        }
        fclose(ppm);
    }

    P2_ASSERT(non_black > 0u);
    rs_display_destroy(&disp);
    rs_spice_channel_close(&disp_ch);
    rs_spice_channel_close(&main_ch);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = sizeof(pw) });
    return 0;
}
