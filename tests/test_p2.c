/* SPDX-License-Identifier: MIT */
#include "test_p2.h"

#include "rs_display.h"
#include "rs_img_decoders.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <pthread.h>
#include <stdatomic.h>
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
     * The clip rects sit inline after the clip type (spice.proto `ClipRects rects @to_ptr`).
     * Header: 20 + (1 + 4 num + 16 rect) + 4(src_bmp) + 16(src_area) + 2(rop) + 1 + 13 = 77.
     */
    uint8_t msg[256];
    memset(msg, 0, sizeof(msg));
    rs_put_u32_le(msg + 0, 0u);
    put_rect(msg + 4, 0, 0, 2, 2);
    msg[20] = RS_SPICE_CLIP_RECTS;
    /* ClipRects: 1 rect [1,1,2,2) */
    rs_put_u32_le(msg + 21, 1u);
    put_rect(msg + 25, 1, 1, 2, 2);
    uint32_t img_off = 77u;
    uint32_t pix_off = img_off + 18u + 14u + 4u; /* img_desc(18)+bmp(14)+pal_off(4); pixels inline */
    rs_put_u32_le(msg + 41, img_off);
    put_rect(msg + 45, 0, 0, 2, 2);
    rs_put_u16_le(msg + 61, RS_SPICE_ROPD_OP_PUT);

    /* SpiceImageDescriptor: id=42, BITMAP, CACHE_ME, 2x2 */
    rs_put_u64_le(msg + img_off + 0, 42u);
    msg[img_off + 8] = RS_SPICE_IMAGE_TYPE_BITMAP;
    msg[img_off + 9] = RS_SPICE_IMAGE_FLAG_CACHE_ME;
    rs_put_u32_le(msg + img_off + 10, 2u);
    rs_put_u32_le(msg + img_off + 14, 2u);

    /* SpiceBitmap: 24BIT, bottom-up (flags=0), 2x2, stride=8 (padded), pal=0, inline pixels */
    size_t boff = img_off + 18u;
    msg[boff + 0] = RS_SPICE_BITMAP_FMT_24BIT;
    msg[boff + 1] = 0u; /* bottom-up */
    rs_put_u32_le(msg + boff + 2, 2u);
    rs_put_u32_le(msg + boff + 6, 2u);
    rs_put_u32_le(msg + boff + 10, 8u);
    rs_put_u32_le(msg + boff + 14, 0u);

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

    /* Regression: exact 97-byte DISPLAY_DRAW_COPY with 1x1 32-bit inline BITMAP (no data_off) */
    uint8_t msg_97[97];
    memset(msg_97, 0, sizeof(msg_97));
    rs_put_u32_le(msg_97 + 0, 0u);
    put_rect(msg_97 + 4, 0, 0, 1, 1);
    msg_97[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(msg_97 + 21, 57u);
    put_rect(msg_97 + 25, 0, 0, 1, 1);
    rs_put_u16_le(msg_97 + 41, RS_SPICE_ROPD_OP_PUT);
    rs_put_u64_le(msg_97 + 57, 101u);
    msg_97[57 + 8] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(msg_97 + 57 + 10, 1u);
    rs_put_u32_le(msg_97 + 57 + 14, 1u);
    msg_97[75 + 0] = RS_SPICE_BITMAP_FMT_32BIT;
    msg_97[75 + 1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN;
    rs_put_u32_le(msg_97 + 75 + 2, 1u);
    rs_put_u32_le(msg_97 + 75 + 6, 1u);
    rs_put_u32_le(msg_97 + 75 + 10, 4u);
    rs_put_u32_le(msg_97 + 75 + 14, 0u); /* pal_off = 0 */
    rs_put_u32_le(msg_97 + 93, 0x00112233u); /* inline pixel */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = msg_97, .size = sizeof(msg_97) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 0u) == 0xff112233u);

    /* Regression: 2x1 8BIT inline BITMAP with SpicePalette placed after inline pixels */
    uint8_t msg_pal[117];
    memset(msg_pal, 0, sizeof(msg_pal));
    rs_put_u32_le(msg_pal + 0, 0u);
    put_rect(msg_pal + 4, 0, 1, 1, 3);
    msg_pal[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(msg_pal + 21, 57u);
    put_rect(msg_pal + 25, 0, 0, 1, 2);
    rs_put_u16_le(msg_pal + 41, RS_SPICE_ROPD_OP_PUT);
    rs_put_u64_le(msg_pal + 57, 102u);
    msg_pal[57 + 8] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(msg_pal + 57 + 10, 2u);
    rs_put_u32_le(msg_pal + 57 + 14, 1u);
    msg_pal[75 + 0] = RS_SPICE_BITMAP_FMT_8BIT;
    msg_pal[75 + 1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN;
    rs_put_u32_le(msg_pal + 75 + 2, 2u);
    rs_put_u32_le(msg_pal + 75 + 6, 1u);
    rs_put_u32_le(msg_pal + 75 + 10, 2u);
    rs_put_u32_le(msg_pal + 75 + 14, 95u); /* pal_off after 2 inline pixels */
    msg_pal[93] = 1u;
    msg_pal[94] = 2u;
    rs_put_u64_le(msg_pal + 95 + 0, 0x1234u); /* palette.unique */
    rs_put_u16_le(msg_pal + 95 + 8, 3u);      /* palette.num_ents */
    rs_put_u32_le(msg_pal + 95 + 10, 0x00000000u);
    rs_put_u32_le(msg_pal + 95 + 14, 0x00aabbccu);
    rs_put_u32_le(msg_pal + 95 + 18, 0x00112233u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = msg_pal, .size = sizeof(msg_pal) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 4u) == 0xffaabbccu);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 8u) == 0xff112233u);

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

    /* Synthetic SPICE v2 LZ4 2x1 top-down (top_down(1) + FMT_32BIT(1) + blk_sz(4 BE) + block) */
    uint8_t lz4_payload[1 + 1 + 4 + 1 + 8] = {
        1u,                        /* top_down */
        RS_SPICE_BITMAP_FMT_32BIT, /* format */
        0u, 0u, 0u, 9u,            /* block_size = 9 BE */
        0x80u,                     /* 8 literal bytes, no match */
        0x01u, 0x02u, 0x03u, 0x12u,
        0x04u, 0x05u, 0x06u, 0x34u,
    };
    uint8_t out_lz4[8] = { 0 };
    P2_ASSERT(rs_decode_lz4(
        alloc,
        (proven_mem_view_t){ .ptr = lz4_payload, .size = sizeof(lz4_payload) },
        2u, 1u, out_lz4, sizeof(out_lz4)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_lz4 + 0) == 0xff030201u);
    P2_ASSERT(rs_get_u32_le(out_lz4 + 4) == 0xff060504u);

    /* Malformed QUIC header and truncated QUIC stream rejected cleanly */
    uint8_t bad_quic[24] = { 'B', 'A', 'D', '!' };
    P2_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = bad_quic, .size = sizeof(bad_quic) },
        2u, 1u, out_lz4, sizeof(out_lz4)) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t trunc_quic[20] = { 0 };
    rs_put_u32_le(trunc_quic + 0, 0x43495551u); /* "QUIC" */
    rs_put_u32_le(trunc_quic + 4, 0u);
    rs_put_u32_le(trunc_quic + 8, 4u);          /* RGB32 */
    rs_put_u32_le(trunc_quic + 12, 2u);
    rs_put_u32_le(trunc_quic + 16, 1u);
    P2_ASSERT(rs_decode_quic(
        alloc,
        (proven_mem_view_t){ .ptr = trunc_quic, .size = sizeof(trunc_quic) },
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
    uint8_t tmsg[20 + 1 + 28 + 18 + 18 + 8];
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
    uint32_t tpix = tbmp + 18u;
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

static proven_err_t p2_mock_video_gradient(
    void *ctx,
    uint32_t stream_id,
    uint32_t codec_type,
    proven_mem_view_t frame_bytes,
    uint32_t width,
    uint32_t height,
    uint8_t *out_bgra,
    size_t out_size) {
    (void)ctx;
    (void)stream_id;
    if (codec_type != RS_SPICE_VIDEO_CODEC_H264 || frame_bytes.size < 1u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (out_size < (size_t)width * (size_t)height * 4u) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    for (uint32_t y = 0u; y < height; ++y) {
        for (uint32_t x = 0u; x < width; ++x) {
            uint8_t *px = out_bgra + ((size_t)y * (size_t)width + (size_t)x) * 4u;
            px[0] = (uint8_t)(x + 1u);
            px[1] = (uint8_t)(y + 1u);
            px[2] = 0x55u;
            px[3] = 0xffu;
        }
    }
    return PROVEN_OK;
}

static int test_stream_v2_create_clip_and_crop(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);
    st.decode_video_fn = p2_mock_video_gradient;

    uint8_t sc[20];
    rs_put_u32_le(sc + 0, 0u);
    rs_put_u32_le(sc + 4, 4u);
    rs_put_u32_le(sc + 8, 4u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);

    /* SPICE v2 51-byte STREAM_CREATE (stream 4x4, src 2x2 -> dest [0,0,4,4), CLIP_NONE) */
    uint8_t stc[51];
    memset(stc, 0, sizeof(stc));
    rs_put_u32_le(stc + 0, 0u);
    rs_put_u32_le(stc + 4, 7u); /* id */
    stc[8] = 1u;                 /* flags = TOP_DOWN */
    stc[9] = RS_SPICE_VIDEO_CODEC_H264;
    rs_put_u32_le(stc + 18, 4u); /* stream_w */
    rs_put_u32_le(stc + 22, 4u); /* stream_h */
    rs_put_u32_le(stc + 26, 2u); /* src_w (macroblock crop check) */
    rs_put_u32_le(stc + 30, 2u); /* src_h */
    put_rect(stc + 34, 0, 0, 4, 4);
    stc[50] = RS_SPICE_CLIP_NONE;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc, .size = sizeof(stc) }) == PROVEN_OK);

    /* STREAM_CLIP: restrict id=7 to clip rect [1,1,3,3) */
    uint8_t sclip[25];
    memset(sclip, 0, sizeof(sclip));
    rs_put_u32_le(sclip + 0, 7u);
    sclip[4] = RS_SPICE_CLIP_RECTS;
    rs_put_u32_le(sclip + 5, 1u); /* rects inline, as a real server sends them */
    put_rect(sclip + 9, 1, 1, 3, 3);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CLIP,
        (proven_mem_view_t){ .ptr = sclip, .size = sizeof(sclip) }) == PROVEN_OK);

    /* STREAM_DATA (12-byte hdr + 1-byte dummy frame) */
    uint8_t sdata[13] = { 0 };
    rs_put_u32_le(sdata + 0, 7u);
    rs_put_u32_le(sdata + 8, 1u);
    sdata[12] = 0x01u;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
        (proven_mem_view_t){ .ptr = sdata, .size = sizeof(sdata) }) == PROVEN_OK);
    P2_ASSERT(st.stats.stream_frames == 1u);
    /* Stream bookkeeping feeds the "[Video]" log and Session Info. */
    P2_ASSERT(st.stats.streams_created == 1u);
    P2_ASSERT(st.stats.last_stream_codec == RS_SPICE_VIDEO_CODEC_H264);
    P2_ASSERT(st.stats.last_stream_w == 4u && st.stats.last_stream_h == 4u);
    P2_ASSERT(st.stats.stream_frames_by_codec[RS_SPICE_VIDEO_CODEC_H264] == 1u);
    P2_ASSERT(st.stats.stream_errors_by_codec[RS_SPICE_VIDEO_CODEC_H264] == 0u);
    /* A frame the decoder rejects (empty payload) counts as a codec error. */
    uint8_t sbad[12] = { 0 };
    rs_put_u32_le(sbad + 0, 7u);
    rs_put_u32_le(sbad + 8, 0u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
        (proven_mem_view_t){ .ptr = sbad, .size = sizeof(sbad) }) == PROVEN_OK);
    P2_ASSERT(st.stats.stream_errors_by_codec[RS_SPICE_VIDEO_CODEC_H264] == 1u);
    P2_ASSERT(st.stats.stream_frames_by_codec[RS_SPICE_VIDEO_CODEC_H264] == 1u);

    const rs_surface_t *prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr);
    /* (0,0) outside clip [1,1,3,3) must stay 0; (2,2) inside clip uses cropped src (1,1) -> R=0x55,G=2,B=2 */
    P2_ASSERT(rs_get_u32_le(prim->pixels + 0u) == 0u);
    uint32_t c22 = rs_get_u32_le(prim->pixels + (2u * 4u + 2u) * 4u);
    P2_ASSERT((c22 & 0xffu) == 2u && ((c22 >> 8) & 0xffu) == 2u && ((c22 >> 16) & 0xffu) == 0x55u);

    rs_display_destroy(&st);
    return 0;
}

/* A stream without TOP_DOWN is flipped (spice-gtk does the same); the create's clip rects are inline */
static int test_stream_bottom_up_and_inline_clip(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 1024u * 1024u);
    st.decode_video_fn = p2_mock_video_gradient;

    uint8_t sc[20];
    rs_put_u32_le(sc + 0, 0u);
    rs_put_u32_le(sc + 4, 4u);
    rs_put_u32_le(sc + 8, 4u);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);

    /* STREAM_CREATE 4x4, flags = 0 (bottom-up), clip RECTS {1 rect: rows 0-2} inline */
    uint8_t stc[71];
    memset(stc, 0, sizeof(stc));
    rs_put_u32_le(stc + 4, 9u);
    stc[8] = 0u;
    stc[9] = RS_SPICE_VIDEO_CODEC_H264;
    rs_put_u32_le(stc + 18, 4u);
    rs_put_u32_le(stc + 22, 4u);
    rs_put_u32_le(stc + 26, 4u);
    rs_put_u32_le(stc + 30, 4u);
    put_rect(stc + 34, 0, 0, 4, 4);
    stc[50] = RS_SPICE_CLIP_RECTS;
    rs_put_u32_le(stc + 51, 1u);
    put_rect(stc + 55, 0, 0, 3, 4);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
        (proven_mem_view_t){ .ptr = stc, .size = sizeof(stc) }) == PROVEN_OK);

    uint8_t sdata[13] = { 0 };
    rs_put_u32_le(sdata + 0, 9u);
    rs_put_u32_le(sdata + 8, 1u);
    sdata[12] = 0x01u;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
        (proven_mem_view_t){ .ptr = sdata, .size = sizeof(sdata) }) == PROVEN_OK);
    P2_ASSERT(st.stats.stream_frames == 1u);

    const rs_surface_t *prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr);
    /* Decoder row 3 (G=4) lands on screen row 0, decoder row 1 (G=2) on screen row 2 */
    P2_ASSERT(((rs_get_u32_le(prim->pixels + 0u) >> 8) & 0xffu) == 4u);
    P2_ASSERT(((rs_get_u32_le(prim->pixels + (2u * 4u) * 4u) >> 8) & 0xffu) == 2u);
    /* Row 3 is outside the clip */
    P2_ASSERT(rs_get_u32_le(prim->pixels + (3u * 4u) * 4u) == 0u);

    rs_display_destroy(&st);
    return 0;
}

static int test_codec_v2_lz_glz_lz4_and_alpha(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* C-04: Multi-block LZ4 with cross-block match, 16BIT / 24BIT / RGBA, and bottom-up flip */
    /* 4x2 FMT_16BIT (16 bytes raw = 8 bytes blk0 + 8 bytes blk1 copied from blk0 at offset=8) */
    uint8_t lz4_multi16[] = {
        0u,                        /* top_down = 0 */
        RS_SPICE_BITMAP_FMT_16BIT, /* format */
        0u, 0u, 0u, 9u,            /* block 0 size */
        0x80u,                     /* 8 literal bytes (4 pixels: red, green, blue, white) */
        0x00u, 0x7cu,              /* x1r5g5b5 LE: r=31, g=0, b=0 */
        0xe0u, 0x03u,              /* g=31 */
        0x1fu, 0x00u,              /* b=31 */
        0xffu, 0x7fu,              /* white */
        0u, 0u, 0u, 4u,            /* block 1 size */
        0x04u,                     /* 0 literals, match len = 4 + 4 = 8 bytes */
        0x08u, 0x00u,              /* offset = 8 (crosses back into block 0) */
        0x00u,                     /* final token: 0 literals -> end of block */
    };
    /* Wait: final byte 0x00 emits 0 literals + stops because ip == src_len (blk_sz=4)! */
    uint8_t out_16[4u * 2u * 4u] = { 0 };
    P2_ASSERT(rs_decode_lz4(
        alloc,
        (proven_mem_view_t){ .ptr = lz4_multi16, .size = sizeof(lz4_multi16) },
        4u, 2u, out_16, sizeof(out_16)) == PROVEN_OK);
    /* top_down = 0 so row 1 decoded from blk1 becomes top row 0 */
    P2_ASSERT(rs_get_u32_le(out_16 + 0) == 0xffff0000u);
    P2_ASSERT(rs_get_u32_le(out_16 + 4) == 0xff00ff00u);
    P2_ASSERT(rs_get_u32_le(out_16 + 8) == 0xff0000ffu);
    P2_ASSERT(rs_get_u32_le(out_16 + 12) == 0xffffffffu);
    P2_ASSERT(rs_get_u32_le(out_16 + 16) == 0xffff0000u);

    /* C-04: FMT_24BIT and FMT_RGBA */
    uint8_t lz4_24[] = {
        1u, RS_SPICE_BITMAP_FMT_24BIT,
        0u, 0u, 0u, 7u,
        0x60u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u,
    };
    uint8_t out_24[8] = { 0 };
    P2_ASSERT(rs_decode_lz4(
        alloc, (proven_mem_view_t){ .ptr = lz4_24, .size = sizeof(lz4_24) },
        2u, 1u, out_24, sizeof(out_24)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_24 + 0) == 0xff332211u);
    P2_ASSERT(rs_get_u32_le(out_24 + 4) == 0xff665544u);

    uint8_t lz4_rgba[] = {
        1u, RS_SPICE_BITMAP_FMT_RGBA,
        0u, 0u, 0u, 9u,
        0x80u, 0x10u, 0x20u, 0x30u, 0x40u, 0x50u, 0x60u, 0x70u, 0x80u,
    };
    uint8_t out_rgba_lz4[8] = { 0 };
    P2_ASSERT(rs_decode_lz4(
        alloc, (proven_mem_view_t){ .ptr = lz4_rgba, .size = sizeof(lz4_rgba) },
        2u, 1u, out_rgba_lz4, sizeof(out_rgba_lz4)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_rgba_lz4 + 0) == 0x40302010u);
    P2_ASSERT(rs_get_u32_le(out_rgba_lz4 + 4) == 0x80706050u);

    uint8_t lz4_bad_fmt[] = { 1u, RS_SPICE_BITMAP_FMT_8BIT, 0u, 0u, 0u, 1u, 0x00u };
    P2_ASSERT(rs_decode_lz4(
        alloc, (proven_mem_view_t){ .ptr = lz4_bad_fmt, .size = sizeof(lz4_bad_fmt) },
        1u, 1u, out_rgba_lz4, 4u) == PROVEN_ERR_UNSUPPORTED);

    /* C-05: rs_decode_lz_alpha requires 28-byte "  ZL" header */
    uint8_t raw_alpha_no_hdr[5] = { 3u, 0x10u, 0x20u, 0x30u, 0x40u };
    uint8_t alpha_dst[16] = { 0 };
    P2_ASSERT(rs_decode_lz_alpha(
        (proven_mem_view_t){ .ptr = raw_alpha_no_hdr, .size = sizeof(raw_alpha_no_hdr) },
        2u, 2u, true, alpha_dst, sizeof(alpha_dst)) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t valid_alpha[28u + 5u] = { 0 };
    rs_put_u32_le(valid_alpha + 0, 0x4c5a2020u);
    put_u32_be(valid_alpha + 4, 0x00010001u);
    put_u32_be(valid_alpha + 8, 10u); /* XXXA */
    put_u32_be(valid_alpha + 12, 2u);
    put_u32_be(valid_alpha + 16, 2u);
    put_u32_be(valid_alpha + 20, 8u);
    put_u32_be(valid_alpha + 24, 1u); /* top_down */
    memcpy(valid_alpha + 28, raw_alpha_no_hdr, sizeof(raw_alpha_no_hdr));
    P2_ASSERT(rs_decode_lz_alpha(
        (proven_mem_view_t){ .ptr = valid_alpha, .size = sizeof(valid_alpha) },
        2u, 2u, true, alpha_dst, sizeof(alpha_dst)) == PROVEN_OK);
    P2_ASSERT(alpha_dst[3] == 0x10u && alpha_dst[7] == 0x20u &&
              alpha_dst[11] == 0x30u && alpha_dst[15] == 0x40u);
    /* top_down flag mismatch rejected */
    P2_ASSERT(rs_decode_lz_alpha(
        (proven_mem_view_t){ .ptr = valid_alpha, .size = sizeof(valid_alpha) },
        2u, 2u, false, alpha_dst, sizeof(alpha_dst)) == PROVEN_ERR_INVALID_FORMAT);

    /* H-12: LZ_RGB16 uses big-endian 16-bit x1r5g5b5 pixels + M-07 GLZ copy alpha=0xff */
    uint8_t lz16[4u + 28u + 5u] = { 0 };
    rs_put_u32_le(lz16 + 0, 28u + 5u);
    rs_put_u32_le(lz16 + 4, 0x4c5a2020u);
    put_u32_be(lz16 + 8, 0x00010001u);
    put_u32_be(lz16 + 12, 6u); /* RS_LZ_TYPE_RGB16 */
    put_u32_be(lz16 + 16, 2u);
    put_u32_be(lz16 + 20, 1u);
    put_u32_be(lz16 + 24, 4u);
    put_u32_be(lz16 + 28, 1u);
    lz16[32] = 1u; /* 2 literal pixels */
    lz16[33] = 0x7cu; lz16[34] = 0x00u; /* BE 0x7c00 -> pure red (r=31) */
    lz16[35] = 0x00u; lz16[36] = 0x1fu; /* BE 0x001f -> pure blue (b=31) */
    uint8_t out_lz16[8] = { 0 };
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 10u,
        (proven_mem_view_t){ .ptr = lz16, .size = sizeof(lz16) }, 0u,
        2u, 1u, nullptr, out_lz16, sizeof(out_lz16)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(out_lz16 + 0) == 0xffff0000u);
    P2_ASSERT(rs_get_u32_le(out_lz16 + 4) == 0xff0000ffu);

    /* M-07: Insert RGBA image id=1 into GLZ dict with alpha=0x40, then decode RGB32 id=2 copying from id=1 */
    rs_glz_dict_t dict;
    rs_glz_dict_init(&dict, 1024u * 1024u);
    uint8_t glz1[4u + 33u + 1u + 3u + 1u + 1u] = { 0 };
    rs_put_u32_le(glz1 + 0, 33u + 6u);
    rs_put_u32_le(glz1 + 4, 0x4c5a2020u);
    put_u32_be(glz1 + 8, 0x00010001u);
    glz1[12] = (uint8_t)((1u << 4) | 9u); /* top_down=1 | LZ_TYPE_RGBA(9) */
    put_u32_be(glz1 + 13, 1u);
    put_u32_be(glz1 + 17, 1u);
    put_u32_be(glz1 + 21, 4u);
    glz1[25 + 7] = 1u; /* glz_id = 1 BE */
    glz1[37] = 0u; /* 1 literal RGB px */
    glz1[38] = 0x11u; glz1[39] = 0x22u; glz1[40] = 0x33u;
    glz1[41] = 0u; /* 1 literal A8 px */
    glz1[42] = 0x40u;
    uint8_t glz_out[4] = { 0 };
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 1u,
        (proven_mem_view_t){ .ptr = glz1, .size = sizeof(glz1) }, 0u,
        1u, 1u, &dict, glz_out, sizeof(glz_out)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(glz_out) == 0x40332211u);

    uint8_t glz2[4u + 33u + 3u] = { 0 };
    rs_put_u32_le(glz2 + 0, 33u + 3u);
    rs_put_u32_le(glz2 + 4, 0x4c5a2020u);
    put_u32_be(glz2 + 8, 0x00010001u);
    glz2[12] = (uint8_t)((1u << 4) | 8u); /* top_down=1 | LZ_TYPE_RGB32(8) */
    put_u32_be(glz2 + 13, 1u);
    put_u32_be(glz2 + 17, 1u);
    put_u32_be(glz2 + 21, 4u);
    glz2[25 + 7] = 2u; /* glz_id = 2 BE */
    glz2[36] = 1u;     /* win_head_dist = 1 */
    glz2[37] = (uint8_t)(1u << 5); /* len=1, pixel_flag=0, pixel_ofs_lo=0 */
    glz2[38] = 0u;                 /* pixel_ofs = 0 */
    glz2[39] = 1u;                 /* image_dist = 1 -> id=1 */
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 2u,
        (proven_mem_view_t){ .ptr = glz2, .size = sizeof(glz2) }, 0u,
        1u, 1u, &dict, glz_out, sizeof(glz_out)) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(glz_out) == 0xff332211u);
    rs_glz_dict_reset(alloc, &dict);

    /* M-06: ZLIB_GLZ_RGB rejects glz_size > max_glz (1x1 -> max_glz = 4100) */
    uint8_t zglz_ov[16] = { 0 };
    rs_put_u32_le(zglz_ov + 0, 8192u);
    rs_put_u32_le(zglz_ov + 4, 2u);
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_ZLIB_GLZ_RGB, 3u,
        (proven_mem_view_t){ .ptr = zglz_ov, .size = sizeof(zglz_ov) }, 0u,
        1u, 1u, nullptr, glz_out, sizeof(glz_out)) == PROVEN_ERR_INVALID_FORMAT);

    /* M-05: LZ_PLT rejects overflowing expected_w without signed int32_t overflow */
    uint8_t lz_plt_ov[5u + 4u + 28u] = { 0 };
    uint32_t bad_w = ((uint32_t)INT32_MAX / 4u) + 1u;
    rs_put_u32_le(lz_plt_ov + 1, 28u);
    rs_put_u32_le(lz_plt_ov + 9, 0x4c5a2020u);
    put_u32_be(lz_plt_ov + 13, 0x00010001u);
    put_u32_be(lz_plt_ov + 17, 5u); /* PLT8 */
    put_u32_be(lz_plt_ov + 21, bad_w);
    put_u32_be(lz_plt_ov + 25, 1u);
    put_u32_be(lz_plt_ov + 29, bad_w);
    put_u32_be(lz_plt_ov + 33, 1u);
    P2_ASSERT(rs_decode_lz(
        alloc, RS_SPICE_IMAGE_TYPE_LZ_PLT, 4u,
        (proven_mem_view_t){ .ptr = lz_plt_ov, .size = sizeof(lz_plt_ov) }, 0u,
        bad_w, 1u, nullptr, glz_out, sizeof(glz_out)) == PROVEN_ERR_OVERFLOW);

    return 0;
}

/* ---- Clean MIT SPICE QUIC test encoder helper for round-trip verification ---- */
typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   byte_pos;
    uint32_t io_word;
    uint32_t io_avail;
} p2_qenc_bs_t;

static void p2_qenc_write_word(p2_qenc_bs_t *bs) {
    if (bs->byte_pos + 4u <= bs->cap) {
        rs_put_u32_le(bs->buf + bs->byte_pos, bs->io_word);
    }
    bs->byte_pos += 4u;
}

static void p2_qenc_put(p2_qenc_bs_t *bs, uint32_t word, uint32_t len) {
    int delta = (int)bs->io_avail - (int)len;
    if (delta >= 0) {
        bs->io_avail = (uint32_t)delta;
        bs->io_word |= word << bs->io_avail;
        return;
    }
    uint32_t shift = (uint32_t)(-delta);
    bs->io_word |= word >> shift;
    p2_qenc_write_word(bs);
    bs->io_avail = 32u - shift;
    bs->io_word = word << bs->io_avail;
}

static void p2_qenc_put32(p2_qenc_bs_t *bs, uint32_t word) {
    p2_qenc_put(bs, word >> 16, 16u);
    p2_qenc_put(bs, word & 0xffffu, 16u);
}

static void p2_qenc_flush(p2_qenc_bs_t *bs) {
    if (bs->io_avail > 0u && bs->io_avail != 32u) {
        p2_qenc_put(bs, 0u, bs->io_avail);
    }
    p2_qenc_put32(bs, 0u);
    p2_qenc_put(bs, 0u, 1u);
}

static const uint32_t k_p2_tabrand[256] = {
    0x02c57542u, 0x35427717u, 0x2f5a2153u, 0x9244f155u, 0x7bd26d07u, 0x354c6052u, 0x57329b28u, 0x2993868eu,
    0x6cd8808cu, 0x147b46e0u, 0x99db66afu, 0xe32b4cacu, 0x1b671264u, 0x9d433486u, 0x62a4c192u, 0x06089a4bu,
    0x9e3dce44u, 0xdaabee13u, 0x222425eau, 0xa46f331du, 0xcd589250u, 0x8bb81d7fu, 0xc8b736b9u, 0x35948d33u,
    0xd7ac7fd0u, 0x5fbe2803u, 0x2cfbc105u, 0x013dbc4eu, 0x7a37820fu, 0x39f88e9eu, 0xedd58794u, 0xc5076689u,
    0xfcada5a4u, 0x64c2f46du, 0xb3ba3243u, 0x8974b4f9u, 0x5a05aebdu, 0x20afcd00u, 0x39e2b008u, 0x88a18a45u,
    0x600bde29u, 0xf3971aceu, 0xf37b0a6bu, 0x7041495bu, 0x70b707abu, 0x06beffbbu, 0x4206051fu, 0xe13c4ee3u,
    0xc1a78327u, 0x91aa067cu, 0x8295f72au, 0x732917a6u, 0x1d871b4du, 0x4048f136u, 0xf1840e7eu, 0x6a6048c1u,
    0x696cb71au, 0x7ff501c3u, 0x0fc6310bu, 0x57e0f83du, 0x8cc26e74u, 0x11a525a2u, 0x946934c7u, 0x7cd888f0u,
    0x8f9d8604u, 0x4f86e73bu, 0x04520316u, 0xdeeea20cu, 0xf1def496u, 0x67687288u, 0xf540c5b2u, 0x22401484u,
    0x3478658au, 0xc2385746u, 0x01979c2cu, 0x5dad73c8u, 0x0321f58bu, 0xf0fedbeeu, 0x92826ddfu, 0x284bec73u,
    0x5b1a1975u, 0x03df1e11u, 0x20963e01u, 0xa17cf12bu, 0x740d776eu, 0xa7a6bf3cu, 0x01b5cce4u, 0x1118aa76u,
    0xfc6fac0au, 0xce927e9bu, 0x00bf2567u, 0x806f216cu, 0xbca69056u, 0x795bd3e9u, 0xc9dc4557u, 0x8929b6c2u,
    0x789d52ecu, 0x3f3fbf40u, 0xb9197368u, 0xa38c15b5u, 0xc3b44fa8u, 0xca8333b0u, 0xb7e8d590u, 0xbe807febu,
    0xbf5f8360u, 0xd99e2f5cu, 0x372928e1u, 0x7c757c4cu, 0x0db5b154u, 0xc01ede02u, 0x1fc86e78u, 0x1f3985beu,
    0xb4805c77u, 0x00c880fau, 0x974c1b12u, 0x35ab0214u, 0xb2dc840du, 0x5b00ae37u, 0xd313b026u, 0xb260969du,
    0x7f4c8879u, 0x1734c4d3u, 0x49068631u, 0xb9f6a021u, 0x6b863e6fu, 0xcee5debfu, 0x29f8c9fbu, 0x53dd6880u,
    0x72b61223u, 0x1f67a9fdu, 0x0a0f6993u, 0x13e59119u, 0x11cca12eu, 0xfe6b6766u, 0x16b6effcu, 0x97918fc4u,
    0xc2b8a563u, 0x94f2f741u, 0x0bfa8c9au, 0xd1537ae8u, 0xc1da349cu, 0x873c60cau, 0x95005b85u, 0x9b5c080eu,
    0xbc8abbd9u, 0xe1eab1d2u, 0x6dac9070u, 0x4ea9ebf1u, 0xe0cf30d4u, 0x1ef5bd7bu, 0xd161043eu, 0x5d2fa2e2u,
    0xff5d3caeu, 0x86ed9f87u, 0x2aa1daa1u, 0xbd731a34u, 0x9e8f4b22u, 0xb1c2c67au, 0xc21758c9u, 0xa182215du,
    0xccb01948u, 0x8d168df7u, 0x04238cfeu, 0x368c3dbcu, 0x0aeadca5u, 0xbad21c24u, 0x0a71fee5u, 0x9fc5d872u,
    0x54c152c6u, 0xfc329483u, 0x6783384au, 0xeddb3e1cu, 0x65f90e30u, 0x884ad098u, 0xce81675au, 0x4b372f7du,
    0x68bf9a39u, 0x43445f1eu, 0x40f8d8cbu, 0x90d5acb6u, 0x4cd07282u, 0x349eeb06u, 0x0c9d5332u, 0x520b24efu,
    0x80020447u, 0x67976491u, 0x2f931ca3u, 0xfe9b0535u, 0xfcd30220u, 0x61a9e6ccu, 0xa487d8d7u, 0x3f7c5dd1u,
    0x7d0127c5u, 0x48f51d15u, 0x60dea871u, 0xc9a91cb7u, 0x58b53bb3u, 0x9d5e0b2du, 0x624a78b4u, 0x30dbee1bu,
    0x9bdf22e7u, 0x1df5c299u, 0x2d5643a7u, 0xf4dd35ffu, 0x03ca8fd6u, 0x53b47ed8u, 0x6f2c19aau, 0xfeb0c1f4u,
    0x49e54438u, 0x2f2577e6u, 0xbf876969u, 0x72440ea9u, 0xfa0bafb8u, 0x74f5b3a0u, 0x7dd357cdu, 0x89ce1358u,
    0x6ef2cddau, 0x1e7767f3u, 0xa6be9fdbu, 0x4f5f88f8u, 0xba994a3au, 0x08ca6b65u, 0xe0893818u, 0x9e00a16au,
    0xf42bfc8fu, 0x9972eedcu, 0x749c8b51u, 0x32c05f5eu, 0xd706805fu, 0x6bfbb7cfu, 0xd9210a10u, 0x31a1db97u,
    0x923a9559u, 0x37a7a1f6u, 0x059f8861u, 0xca493e62u, 0x65157e81u, 0x8f6467ddu, 0xab85ff9fu, 0x9331aff2u,
    0x8616b9f5u, 0xedbd5695u, 0xee7e29b1u, 0x313ac44fu, 0xb903112fu, 0x432ef649u, 0xdc0a36c0u, 0x61cf2bbau,
    0x81474925u, 0xa8b6c7adu, 0xee5931deu, 0xb2f8158du, 0x59fb7409u, 0x2e3dfaedu, 0x9af25a3fu, 0xe1fed4d5u,
};
static const uint16_t k_p2_besttrig[11] = {
    110u, 550u, 900u, 800u, 550u, 400u, 350u, 250u, 140u, 160u, 140u,
};
static const uint8_t k_p2_j[32] = {
    0u, 0u, 0u, 0u, 1u, 1u, 1u, 1u, 2u, 2u, 2u, 2u, 3u, 3u, 3u, 3u,
    4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u,
};

typedef struct {
    uint32_t pcounters[8];
    uint32_t bestcode;
} p2_qenc_bkt_t;

typedef struct {
    uint32_t waitcnt, seed, trigger, wmidx, wmileft;
    uint32_t melcstate, melclen, melcorder;
} p2_qenc_st_t;

typedef struct {
    uint32_t bpc, levels, mask;
    uint32_t n_gr[8], not_gr_cwlen[8];
    uint32_t gcode[256][8], glen[256][8];
    uint8_t  xlat_u2l[256], bmap[256];
} p2_qenc_fam_t;

static void p2_qenc_fam_init(p2_qenc_fam_t *f, uint32_t bpc) {
    memset(f, 0, sizeof(*f));
    f->bpc = bpc;
    f->levels = 1u << bpc;
    f->mask = f->levels - 1u;
    for (uint32_t l = 0u; l < bpc; ++l) {
        uint32_t alt = 26u - bpc;
        uint32_t max_alt = (1u << (bpc - l)) - 1u;
        if (alt > max_alt) alt = max_alt;
        f->n_gr[l] = alt << l;
        uint32_t rem = f->levels - f->n_gr[l];
        uint32_t sbits = 0u;
        if (rem > 1u) {
            uint32_t v = rem - 1u;
            while (v > 0u) { ++sbits; v >>= 1; }
        }
        f->not_gr_cwlen[l] = alt + sbits;
        for (uint32_t b = 0u; b < f->levels; ++b) {
            if (b < f->n_gr[l]) {
                f->gcode[b][l] = (1u << l) | (b & ((1u << l) - 1u));
                f->glen[b][l] = (b >> l) + l + 1u;
            } else {
                f->gcode[b][l] = b - f->n_gr[l];
                f->glen[b][l] = f->not_gr_cwlen[l];
            }
        }
    }
    uint32_t half = f->mask >> 1;
    for (uint32_t s = 0u; s <= f->mask; ++s) {
        f->xlat_u2l[s] = (uint8_t)((s <= half) ? (s << 1) : (((f->mask - s) << 1) + 1u));
    }
    uint32_t bn = 0u, bs = 1u, rc = 2u, bend = 0u;
    do {
        uint32_t bstart = (bn > 0u) ? (bend + 1u) : 0u;
        if (--rc == 0u) { rc = 1u; bs *= 2u; }
        bend = bstart + bs - 1u;
        if (bend + bs >= f->levels) bend = f->levels - 1u;
        for (uint32_t i = bstart; i <= bend; ++i) f->bmap[i] = (uint8_t)bn;
        ++bn;
    } while (bend < f->levels - 1u);
}

static void p2_qenc_st_init(p2_qenc_st_t *st) {
    st->waitcnt = 0u;
    st->seed = 0xffu;
    st->wmidx = 0u;
    st->wmileft = 2048u;
    st->trigger = k_p2_besttrig[0];
    st->melcstate = 0u;
    st->melclen = k_p2_j[0];
    st->melcorder = 1u << st->melclen;
}

static void p2_qenc_update(
    const p2_qenc_fam_t *f, const p2_qenc_st_t *st, p2_qenc_bkt_t *bk, uint8_t sym) {
    uint32_t best = f->bpc - 1u;
    bk->pcounters[best] += f->glen[sym][best];
    uint32_t best_len = bk->pcounters[best];
    for (uint32_t l = f->bpc - 1u; l > 0u;) {
        --l;
        bk->pcounters[l] += f->glen[sym][l];
        if (bk->pcounters[l] < best_len) {
            best_len = bk->pcounters[l];
            best = l;
        }
    }
    bk->bestcode = best;
    if (best_len > st->trigger) {
        for (uint32_t l = 0u; l < f->bpc; ++l) bk->pcounters[l] >>= 1;
    }
}

static void p2_qenc_run(p2_qenc_bs_t *bs, p2_qenc_st_t *st, uint32_t runlen) {
    uint32_t hits = 0u;
    while (runlen >= st->melcorder) {
        ++hits;
        runlen -= st->melcorder;
        if (st->melcstate < 31u) {
            st->melclen = k_p2_j[++st->melcstate];
            st->melcorder = 1u << st->melclen;
        }
    }
    for (uint32_t q = hits / 16u; q > 0u; --q) p2_qenc_put(bs, 0xffffu, 16u);
    if ((hits & 15u) != 0u) p2_qenc_put(bs, (1u << (hits & 15u)) - 1u, hits & 15u);
    p2_qenc_put(bs, runlen, st->melclen + 1u);
    if (st->melcstate > 0u) {
        st->melclen = k_p2_j[--st->melcstate];
        st->melcorder = 1u << st->melclen;
    }
}

static uint32_t p2_qenc_sample(const uint8_t *px, uint32_t off, uint32_t bpc) {
    return (bpc == 5u) ? ((uint32_t)px[off] >> 3) : (uint32_t)px[off];
}

static size_t p2_qenc_encode(
    uint32_t qtype,
    uint32_t width,
    uint32_t height,
    const uint8_t *bgra,
    uint8_t *corr_buf,
    uint8_t *out_blob,
    size_t out_cap) {
    uint32_t bpc = (qtype == 2u) ? 5u : 8u;
    uint32_t nch = (qtype == 1u) ? 1u : ((qtype == 5u) ? 4u : 3u);
    const uint32_t ch_off[4] = { (qtype == 1u) ? 0u : 2u, 1u, 0u, 3u };
    p2_qenc_fam_t fam;
    p2_qenc_fam_init(&fam, bpc);

    p2_qenc_bkt_t bkts[4][8];
    uint8_t *corr[4];
    p2_qenc_st_t rgb_st, ch_st[4];
    p2_qenc_st_init(&rgb_st);
    for (uint32_t c = 0u; c < nch; ++c) {
        memset(bkts[c], 0, sizeof(bkts[c]));
        for (uint32_t b = 0u; b < 8u; ++b) bkts[c][b].bestcode = bpc - 1u;
        p2_qenc_st_init(&ch_st[c]);
        corr[c] = corr_buf + c * ((size_t)width + 1u) + 1u;
    }

    p2_qenc_bs_t bs = { .buf = out_blob, .cap = out_cap, .io_avail = 32u };
    p2_qenc_put32(&bs, 0x43495551u);
    p2_qenc_put32(&bs, 0u);
    p2_qenc_put32(&bs, qtype);
    p2_qenc_put32(&bs, width);
    p2_qenc_put32(&bs, height);

    size_t row_stride = (size_t)width * 4u;
    for (uint32_t y = 0u; y < height; ++y) {
        const uint8_t *cur = bgra + (size_t)y * row_stride;
        const uint8_t *prev = (y > 0u) ? (cur - row_stride) : nullptr;
        uint32_t pass_cnt = (qtype == 5u) ? 2u : 1u;
        for (uint32_t pass = 0u; pass < pass_cnt; ++pass) {
            uint32_t cs = (pass == 0u) ? 0u : 3u;
            uint32_t cc = (pass == 0u) ? ((qtype == 1u) ? 1u : 3u) : 1u;
            p2_qenc_st_t *st = (qtype == 1u || pass == 1u) ? &ch_st[cs] : &rgb_st;
            bool is_rgb = (qtype != 1u && pass == 0u);

            for (uint32_t k = 0u; k < cc; ++k) {
                corr[cs + k][-1] = (y == 0u) ? 0u : corr[cs + k][0];
            }

            uint32_t pos = 0u, rem = width;
            while (pos < width) {
                uint32_t seg_w = rem;
                bool adv_wm = (st->wmidx < 6u && st->wmileft <= rem);
                if (adv_wm) seg_w = st->wmileft;
                uint32_t end = pos + seg_w;
                if (seg_w > 0u) {
                    uint32_t wmask = (1u << st->wmidx) - 1u;
                    uint32_t i = pos;
                    uint32_t run_index = 0u;
                    int stopidx = 0;

                    if (i == 0u) {
                        for (uint32_t k = 0u; k < cc; ++k) {
                            uint32_t v = p2_qenc_sample(cur, ch_off[cs + k], bpc);
                            uint32_t pr = (y == 0u) ? 0u : p2_qenc_sample(prev, ch_off[cs + k], bpc);
                            uint8_t sym = fam.xlat_u2l[(v - pr) & fam.mask];
                            corr[cs + k][0] = sym;
                            uint32_t l = bkts[cs + k][fam.bmap[corr[cs + k][-1] & fam.mask]].bestcode;
                            p2_qenc_put(&bs, fam.gcode[sym][l], fam.glen[sym][l]);
                        }
                        if (st->waitcnt > 0u) {
                            --st->waitcnt;
                        } else {
                            st->waitcnt = k_p2_tabrand[(++st->seed) & 0xffu] & wmask;
                            for (uint32_t k = 0u; k < cc; ++k) {
                                p2_qenc_update(
                                    &fam, st,
                                    &bkts[cs + k][fam.bmap[corr[cs + k][-1] & fam.mask]],
                                    corr[cs + k][0]);
                            }
                        }
                        stopidx = (int)(++i) + (int)st->waitcnt;
                    } else {
                        stopidx = (int)i + (int)st->waitcnt;
                    }

                    for (;;) {
                        bool did_rle = false;
                        while (stopidx < (int)end) {
                            for (; (int)i <= stopidx; ++i) {
                                if (y > 0u && i > 2u && run_index != i) {
                                    bool peq = is_rgb
                                        ? (prev[(i - 1u) * 4u] == prev[i * 4u] &&
                                           prev[(i - 1u) * 4u + 1u] == prev[i * 4u + 1u] &&
                                           prev[(i - 1u) * 4u + 2u] == prev[i * 4u + 2u])
                                        : (prev[(i - 1u) * 4u + ch_off[cs]] == prev[i * 4u + ch_off[cs]]);
                                    bool ceq = is_rgb
                                        ? (cur[(i - 1u) * 4u] == cur[(i - 2u) * 4u] &&
                                           cur[(i - 1u) * 4u + 1u] == cur[(i - 2u) * 4u + 1u] &&
                                           cur[(i - 1u) * 4u + 2u] == cur[(i - 2u) * 4u + 2u])
                                        : (cur[(i - 1u) * 4u + ch_off[cs]] == cur[(i - 2u) * 4u + ch_off[cs]]);
                                    if (peq && ceq) { did_rle = true; break; }
                                }
                                for (uint32_t k = 0u; k < cc; ++k) {
                                    uint32_t off = ch_off[cs + k];
                                    uint32_t v = p2_qenc_sample(cur + i * 4u, off, bpc);
                                    uint32_t a = p2_qenc_sample(cur + (i - 1u) * 4u, off, bpc);
                                    uint32_t pr = (y == 0u) ? a : ((a + p2_qenc_sample(prev + i * 4u, off, bpc)) >> 1);
                                    uint8_t sym = fam.xlat_u2l[(v - pr) & fam.mask];
                                    corr[cs + k][i] = sym;
                                    uint32_t l = bkts[cs + k][fam.bmap[corr[cs + k][i - 1u] & fam.mask]].bestcode;
                                    p2_qenc_put(&bs, fam.gcode[sym][l], fam.glen[sym][l]);
                                }
                            }
                            if (did_rle) break;
                            for (uint32_t k = 0u; k < cc; ++k) {
                                p2_qenc_update(
                                    &fam, st,
                                    &bkts[cs + k][fam.bmap[corr[cs + k][stopidx - 1] & fam.mask]],
                                    corr[cs + k][stopidx]);
                            }
                            stopidx = (int)i + (int)(k_p2_tabrand[(++st->seed) & 0xffu] & wmask);
                        }
                        if (!did_rle) {
                            for (; i < end; ++i) {
                                if (y > 0u && i > 2u && run_index != i) {
                                    bool peq = is_rgb
                                        ? (prev[(i - 1u) * 4u] == prev[i * 4u] &&
                                           prev[(i - 1u) * 4u + 1u] == prev[i * 4u + 1u] &&
                                           prev[(i - 1u) * 4u + 2u] == prev[i * 4u + 2u])
                                        : (prev[(i - 1u) * 4u + ch_off[cs]] == prev[i * 4u + ch_off[cs]]);
                                    bool ceq = is_rgb
                                        ? (cur[(i - 1u) * 4u] == cur[(i - 2u) * 4u] &&
                                           cur[(i - 1u) * 4u + 1u] == cur[(i - 2u) * 4u + 1u] &&
                                           cur[(i - 1u) * 4u + 2u] == cur[(i - 2u) * 4u + 2u])
                                        : (cur[(i - 1u) * 4u + ch_off[cs]] == cur[(i - 2u) * 4u + ch_off[cs]]);
                                    if (peq && ceq) { did_rle = true; break; }
                                }
                                for (uint32_t k = 0u; k < cc; ++k) {
                                    uint32_t off = ch_off[cs + k];
                                    uint32_t v = p2_qenc_sample(cur + i * 4u, off, bpc);
                                    uint32_t a = p2_qenc_sample(cur + (i - 1u) * 4u, off, bpc);
                                    uint32_t pr = (y == 0u) ? a : ((a + p2_qenc_sample(prev + i * 4u, off, bpc)) >> 1);
                                    uint8_t sym = fam.xlat_u2l[(v - pr) & fam.mask];
                                    corr[cs + k][i] = sym;
                                    uint32_t l = bkts[cs + k][fam.bmap[corr[cs + k][i - 1u] & fam.mask]].bestcode;
                                    p2_qenc_put(&bs, fam.gcode[sym][l], fam.glen[sym][l]);
                                }
                            }
                        }
                        if (!did_rle) {
                            st->waitcnt = (uint32_t)(stopidx - (int)end);
                            break;
                        }
                        run_index = i;
                        st->waitcnt = (uint32_t)(stopidx - (int)i);
                        uint32_t run_len = 0u;
                        while (i < end) {
                            bool seq = is_rgb
                                ? (cur[i * 4u] == cur[(i - 1u) * 4u] &&
                                   cur[i * 4u + 1u] == cur[(i - 1u) * 4u + 1u] &&
                                   cur[i * 4u + 2u] == cur[(i - 1u) * 4u + 2u])
                                : (cur[i * 4u + ch_off[cs]] == cur[(i - 1u) * 4u + ch_off[cs]]);
                            if (!seq) break;
                            ++run_len;
                            ++i;
                        }
                        p2_qenc_run(&bs, st, run_len);
                        if (i == end) break;
                        stopidx = (int)i + (int)st->waitcnt;
                    }
                }
                pos = end;
                rem -= seg_w;
                if (adv_wm) {
                    ++st->wmidx;
                    st->trigger = k_p2_besttrig[st->wmidx];
                    st->wmileft = 2048u;
                } else if (st->wmidx < 6u) {
                    st->wmileft -= seg_w;
                }
            }
        }
    }

    p2_qenc_flush(&bs);
    return bs.byte_pos;
}

static int test_quic_v2_roundtrip_all_formats(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    uint8_t blob[16384];
    uint8_t src[2100u * 2u * 4u];
    uint8_t dst[2100u * 2u * 4u];
    uint8_t corr[4u * 2101u];

    /* 1. GRAY 6x4 with RLE runs and non-zero pixels */
    for (uint32_t y = 0u; y < 4u; ++y) {
        for (uint32_t x = 0u; x < 6u; ++x) {
            uint8_t g = (x >= 1u && x <= 4u && y >= 1u && y <= 2u) ? 0x42u : (uint8_t)(y * 17u + x * 9u);
            uint8_t *p = src + (y * 6u + x) * 4u;
            p[0] = g; p[1] = g; p[2] = g; p[3] = 0xffu;
        }
    }
    size_t blen = p2_qenc_encode(1u, 6u, 4u, src, corr, blob, sizeof(blob));
    memset(dst, 0, 6u * 4u * 4u);
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 6u, 4u, dst, 6u * 4u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 6u * 4u * 4u) == 0);

    /* 2. RGB16 (5bpc): encode 5-bit quantized samples, verify exact 5->8 expansion */
    for (uint32_t y = 0u; y < 3u; ++y) {
        for (uint32_t x = 0u; x < 5u; ++x) {
            uint32_t r5 = (x * 7u + y * 3u) & 0x1fu;
            uint32_t g5 = (x * 5u + y * 11u) & 0x1fu;
            uint32_t b5 = (x * 3u + y * 13u) & 0x1fu;
            uint8_t *p = src + (y * 5u + x) * 4u;
            p[0] = (uint8_t)((b5 << 3) | (b5 >> 2));
            p[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
            p[2] = (uint8_t)((r5 << 3) | (r5 >> 2));
            p[3] = 0xffu;
        }
    }
    blen = p2_qenc_encode(2u, 5u, 3u, src, corr, blob, sizeof(blob));
    memset(dst, 0, 5u * 3u * 4u);
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 5u, 3u, dst, 5u * 3u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 5u * 3u * 4u) == 0);

    /* 3. RGB24 (type=3) & RGB32 (type=4, ignoring input alpha -> output 0xff) */
    for (uint32_t y = 0u; y < 3u; ++y) {
        for (uint32_t x = 0u; x < 4u; ++x) {
            uint8_t *p = src + (y * 4u + x) * 4u;
            p[0] = (uint8_t)(0x10u + x * 31u);
            p[1] = (uint8_t)(0x80u - y * 29u);
            p[2] = (uint8_t)(0x05u + x * 13u + y * 7u);
            p[3] = 0xffu;
        }
    }
    blen = p2_qenc_encode(3u, 4u, 3u, src, corr, blob, sizeof(blob));
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 4u, 3u, dst, 4u * 3u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 4u * 3u * 4u) == 0);

    blen = p2_qenc_encode(4u, 4u, 3u, src, corr, blob, sizeof(blob));
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 4u, 3u, dst, 4u * 3u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 4u * 3u * 4u) == 0);

    /* 4. RGBA (type=5) row-interleaved RGB + Alpha with flat RLE runs in both planes */
    for (uint32_t y = 0u; y < 4u; ++y) {
        for (uint32_t x = 0u; x < 6u; ++x) {
            uint8_t *p = src + (y * 6u + x) * 4u;
            bool flat = (x >= 1u && x <= 4u && y >= 1u && y <= 2u);
            p[0] = flat ? 0x33u : (uint8_t)(0x20u + x * 19u + y * 5u);
            p[1] = flat ? 0x77u : (uint8_t)(0x50u + x * 7u + y * 23u);
            p[2] = flat ? 0xbbu : (uint8_t)(0xe0u - x * 11u);
            p[3] = flat ? 0x99u : (uint8_t)(0x40u + x * 21u + y * 13u);
        }
    }
    blen = p2_qenc_encode(5u, 6u, 4u, src, corr, blob, sizeof(blob));
    memset(dst, 0, 6u * 4u * 4u);
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 6u, 4u, dst, 6u * 4u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 6u * 4u * 4u) == 0);

    /* 5. Wide GRAY 2100x2 crossing wmileft=2048 segment boundary with RLE in segment 2 */
    for (uint32_t y = 0u; y < 2u; ++y) {
        for (uint32_t x = 0u; x < 2100u; ++x) {
            uint8_t g = (x >= 2050u && x < 2090u) ? 0x7au : (uint8_t)((x * 37u + y * 53u) & 0xffu);
            uint8_t *p = src + (y * 2100u + x) * 4u;
            p[0] = g; p[1] = g; p[2] = g; p[3] = 0xffu;
        }
    }
    blen = p2_qenc_encode(1u, 2100u, 2u, src, corr, blob, sizeof(blob));
    memset(dst, 0, 2100u * 2u * 4u);
    P2_ASSERT(rs_decode_quic(alloc, (proven_mem_view_t){ .ptr = blob, .size = blen }, 2100u, 2u, dst, 2100u * 2u * 4u) == PROVEN_OK);
    P2_ASSERT(memcmp(src, dst, 2100u * 2u * 4u) == 0);

    return 0;
}

static int test_display_batch1b_draw_qmask_cache_and_limits(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_display_state_t st;
    rs_display_init(&st, alloc, 4u * 1024u * 1024u);

    /* H-09: Dynamic surface table > 16 (create 24 surfaces) */
    for (uint32_t sid = 0u; sid < 24u; ++sid) {
        uint8_t sc[20];
        rs_put_u32_le(sc + 0, sid);
        rs_put_u32_le(sc + 4, 8u);
        rs_put_u32_le(sc + 8, 8u);
        rs_put_u32_le(sc + 12, (sid == 1u) ? RS_SPICE_SURFACE_FMT_32_ARGB : RS_SPICE_SURFACE_FMT_32_xRGB);
        rs_put_u32_le(sc + 16, (sid == 0u) ? RS_SPICE_SURFACE_FLAG_PRIMARY : 0u);
        P2_ASSERT(rs_display_handle_msg(
            &st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
            (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);
    }
    P2_ASSERT(rs_display_find_surface(&st, 23u) != nullptr);

    /* L-04: MONITORS_CONFIG sets dirty_rect to primary; non-primary head surface sets dirty_valid */
    rs_display_clear_dirty(&st);
    uint8_t mc[4u + 28u] = { 0 };
    rs_put_u16_le(mc + 0, 1u);
    rs_put_u16_le(mc + 2, 2u);
    rs_put_u32_le(mc + 4u + 0u, 0u);
    rs_put_u32_le(mc + 4u + 4u, 2u); /* surface_id = 2 assigned as head 0 */
    rs_put_u32_le(mc + 4u + 8u, 8u);
    rs_put_u32_le(mc + 4u + 12u, 8u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
        (proven_mem_view_t){ .ptr = mc, .size = sizeof(mc) }) == PROVEN_OK);
    P2_ASSERT(st.dirty_valid && st.dirty_rect.right == 8 && st.dirty_rect.bottom == 8);
    rs_display_clear_dirty(&st);
    uint8_t head_fill[41] = { 0 };
    rs_put_u32_le(head_fill + 0, 2u);
    put_rect(head_fill + 4, 1, 1, 3, 3);
    head_fill[20] = RS_SPICE_CLIP_NONE;
    head_fill[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(head_fill + 22, 0x00abcdefu);
    rs_put_u16_le(head_fill + 26, RS_SPICE_ROPD_OP_PUT);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = head_fill, .size = sizeof(head_fill) }) == PROVEN_OK);
    P2_ASSERT(st.dirty_valid && st.dirty_rect.left == 1 && st.dirty_rect.right == 3);

    /* H-07 & M-08: DRAW_OPAQUE with solid/pattern brush & INVERS_BRUSH + DRAW_FILL INVERS_BRUSH */
    uint8_t opq[128] = { 0 };
    rs_put_u32_le(opq + 0, 0u);
    put_rect(opq + 4, 0, 0, 1, 2);
    opq[20] = RS_SPICE_CLIP_NONE;
    /* base(21) + src_bitmap_off(4) + src_area(16) + solid_brush(5) + rop(2) + scale(1) + qmask(13) = 62 */
    uint32_t opq_src_off = 62u;
    rs_put_u32_le(opq + 21, opq_src_off);
    put_rect(opq + 25, 0, 0, 1, 2);
    opq[41] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(opq + 42, 0x0000ffffu); /* brush cyan -> INVERS_BRUSH -> 0x00ff0000 */
    rs_put_u16_le(opq + 46, RS_SPICE_ROPD_OP_XOR | RS_SPICE_ROPD_INVERS_BRUSH);
    opq[48] = 0u; /* scale_mode */
    /* QMask 13 bytes [49..61] = 0 */
    rs_put_u64_le(opq + opq_src_off + 0u, 100u);
    opq[opq_src_off + 8u] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(opq + opq_src_off + 10u, 2u);
    rs_put_u32_le(opq + opq_src_off + 14u, 1u);
    uint8_t *obmp = opq + opq_src_off + 18u;
    obmp[0] = RS_SPICE_BITMAP_FMT_32BIT;
    obmp[1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN;
    rs_put_u32_le(obmp + 2u, 2u);
    rs_put_u32_le(obmp + 6u, 1u);
    rs_put_u32_le(obmp + 10u, 8u);
    rs_put_u32_le(obmp + 18u, 0x000f0f0fu);
    rs_put_u32_le(obmp + 22u, 0x00ffffffu);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_OPAQUE,
        (proven_mem_view_t){ .ptr = opq, .size = opq_src_off + 18u + 18u + 8u }) == PROVEN_OK);
    const rs_surface_t *prim = rs_display_primary(&st);
    P2_ASSERT(prim != nullptr);
    /* px0: 0x000f0f0f ^ 0x00ff0000 = 0xfff00f0f; px1: 0x00ffffff ^ 0x00ff0000 = 0xff00ffff */
    P2_ASSERT(rs_get_u32_le(prim->pixels + 0u) == 0xfff00f0fu);
    P2_ASSERT(rs_get_u32_le(prim->pixels + 4u) == 0xff00ffffu);

    /* M-08: DRAW_FILL with RS_SPICE_ROPD_INVERS_BRUSH */
    uint8_t invfill[41] = { 0 };
    rs_put_u32_le(invfill + 0, 0u);
    put_rect(invfill + 4, 2, 0, 3, 1);
    invfill[20] = RS_SPICE_CLIP_NONE;
    invfill[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(invfill + 22, 0x00112233u);
    rs_put_u16_le(invfill + 26, RS_SPICE_ROPD_OP_PUT | RS_SPICE_ROPD_INVERS_BRUSH);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = invfill, .size = sizeof(invfill) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (2u * 8u + 0u) * 4u) == 0xffeeddccu);

    /* H-08 & L-05: Self-surface IMAGE_TYPE_SURFACE copy & COPY_BITS multi-clip overlap */
    uint8_t sf_seed[41] = { 0 };
    rs_put_u32_le(sf_seed + 0, 0u);
    put_rect(sf_seed + 4, 0, 0, 2, 2);
    sf_seed[20] = RS_SPICE_CLIP_NONE;
    sf_seed[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(sf_seed + 22, 0x0055aa11u);
    rs_put_u16_le(sf_seed + 26, RS_SPICE_ROPD_OP_PUT);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = sf_seed, .size = sizeof(sf_seed) }) == PROVEN_OK);
    /* Self-surface DRAW_COPY shifting [0,0,2,2) -> [1,1,3,3) (alias snapshot required!) */
    uint8_t sf_copy[57u + 22u] = { 0 };
    rs_put_u32_le(sf_copy + 0, 0u);
    put_rect(sf_copy + 4, 1, 1, 3, 3);
    sf_copy[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(sf_copy + 21, 57u);
    put_rect(sf_copy + 25, 0, 0, 2, 2);
    rs_put_u16_le(sf_copy + 41, RS_SPICE_ROPD_OP_PUT);
    sf_copy[57u + 8u] = RS_SPICE_IMAGE_TYPE_SURFACE;
    rs_put_u32_le(sf_copy + 57u + 18u, 0u); /* source = surface 0 */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = sf_copy, .size = sizeof(sf_copy) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (2u * 8u + 2u) * 4u) == 0xff55aa11u);

    /* L-05: COPY_BITS with 2 clip rects ordered reverse to dy > 0 ([2,0,3,2), [1,0,2,2)) */
    uint8_t sf_band[41] = { 0 };
    rs_put_u32_le(sf_band + 0, 0u);
    put_rect(sf_band + 4, 0, 0, 1, 2);
    sf_band[20] = RS_SPICE_CLIP_NONE;
    sf_band[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(sf_band + 22, 0x00aabbccu);
    rs_put_u16_le(sf_band + 26, RS_SPICE_ROPD_OP_PUT);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = sf_band, .size = sizeof(sf_band) }) == PROVEN_OK);
    put_rect(sf_band + 4, 1, 0, 2, 2);
    rs_put_u32_le(sf_band + 22, 0x00112233u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = sf_band, .size = sizeof(sf_band) }) == PROVEN_OK);
    uint8_t cb2_msg[20 + 5 + 8 + 4 + 32] = { 0 };
    rs_put_u32_le(cb2_msg + 0, 0u);
    put_rect(cb2_msg + 4, 1, 0, 3, 2);
    cb2_msg[20] = RS_SPICE_CLIP_RECTS;
    rs_put_u32_le(cb2_msg + 21, 2u);
    put_rect(cb2_msg + 25, 1, 0, 2, 2); /* clip 0 overwrites row 1 with row 0 */
    put_rect(cb2_msg + 41, 2, 0, 3, 2); /* clip 1 copies row 1 -> MUST see old row 1 (0x00112233), not 0xaabbcc! */
    rs_put_i32_le(cb2_msg + 57, 0); /* src_x = 0 */
    rs_put_i32_le(cb2_msg + 61, 0); /* src_y = 0 (dy = +1) */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb2_msg, .size = sizeof(cb2_msg) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (1u * 8u + 0u) * 4u) == 0xffaabbccu);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (2u * 8u + 0u) * 4u) == 0xff112233u);

    /* M-09: DRAW_ALPHA_BLEND SRC_SURFACE_HAS_ALPHA=0 vs =1 */
    /* Surface 1 is ARGB: put px (0,0) = {B=0x20,G=0x40,R=0x60,A=0x00} (A=0!) */
    rs_surface_t *s1 = (rs_surface_t *)(uintptr_t)rs_display_find_surface(&st, 1u);
    P2_ASSERT(s1 != nullptr);
    rs_put_u32_le(s1->pixels, 0x00604020u);
    /* Fill dst [4,0,5,1) on surface 0 with 0x00000000 */
    put_rect(sf_band + 4, 4, 0, 5, 1);
    rs_put_u32_le(sf_band + 22, 0u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = sf_band, .size = sizeof(sf_band) }) == PROVEN_OK);
    uint8_t ab_surf[43u + 22u] = { 0 };
    rs_put_u32_le(ab_surf + 0, 0u);
    put_rect(ab_surf + 4, 4, 0, 5, 1);
    ab_surf[20] = RS_SPICE_CLIP_NONE;
    ab_surf[21] = 0u;    /* SRC_SURFACE_HAS_ALPHA = 0 -> ignores A=0, uses global_alpha=255! */
    ab_surf[22] = 255u;
    rs_put_u32_le(ab_surf + 23, 43u);
    put_rect(ab_surf + 27, 0, 0, 1, 1);
    ab_surf[43u + 8u] = RS_SPICE_IMAGE_TYPE_SURFACE;
    rs_put_u32_le(ab_surf + 43u + 18u, 1u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND,
        (proven_mem_view_t){ .ptr = ab_surf, .size = sizeof(ab_surf) }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (4u * 8u + 0u) * 4u) == 0xff604020u);

    /* M-10: QMask on DRAW_WHITENESS (normal + INVERS) and truncated BLACKNESS rejected */
    uint8_t blk_short[21] = { 0 };
    blk_short[20] = RS_SPICE_CLIP_NONE;
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_BLACKNESS,
        (proven_mem_view_t){ .ptr = blk_short, .size = sizeof(blk_short) }) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t wm[34u + 18u + 18u + 4u] = { 0 };
    rs_put_u32_le(wm + 0, 0u);
    put_rect(wm + 4, 6, 0, 7, 2);
    wm[20] = RS_SPICE_CLIP_NONE;
    wm[21] = RS_SPICE_MASK_FLAG_INVERS; /* mask pixel 0 -> allow, pixel 1 -> block */
    rs_put_u32_le(wm + 30, 34u);
    wm[34u + 8u] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(wm + 34u + 10u, 2u);
    rs_put_u32_le(wm + 34u + 14u, 1u);
    uint8_t *mb = wm + 52u;
    mb[0] = RS_SPICE_BITMAP_FMT_1BIT_BE;
    mb[1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN;
    rs_put_u32_le(mb + 2u, 2u);
    rs_put_u32_le(mb + 6u, 1u);
    rs_put_u32_le(mb + 10u, 1u);
    mb[18u] = 0x40u; /* bit0=0 (inverted->draw), bit1=1 (inverted->skip) */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS,
        (proven_mem_view_t){ .ptr = wm, .size = sizeof(wm) - 3u }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (6u * 8u + 0u) * 4u) == 0xffffffffu);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (6u * 8u + 1u) * 4u) == 0u);

    /* M-11: PAL_CACHE_ME + PAL_FROM_CACHE + INVAL_PALETTE + INVAL_ALL_PALETTES */
    uint8_t pal_bmp_cache[128] = { 0 };
    rs_put_u32_le(pal_bmp_cache + 0, 0u);
    put_rect(pal_bmp_cache + 4, 7, 0, 8, 1);
    pal_bmp_cache[20] = RS_SPICE_CLIP_NONE;
    rs_put_u32_le(pal_bmp_cache + 21, 57u);
    put_rect(pal_bmp_cache + 25, 0, 0, 1, 1);
    rs_put_u16_le(pal_bmp_cache + 41, RS_SPICE_ROPD_OP_PUT);
    pal_bmp_cache[57u + 8u] = RS_SPICE_IMAGE_TYPE_BITMAP;
    rs_put_u32_le(pal_bmp_cache + 57u + 10u, 1u);
    rs_put_u32_le(pal_bmp_cache + 57u + 14u, 1u);
    uint8_t *pb = pal_bmp_cache + 75u;
    pb[0] = RS_SPICE_BITMAP_FMT_8BIT;
    pb[1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN | RS_SPICE_BITMAP_FLAG_PAL_CACHE_ME;
    rs_put_u32_le(pb + 2u, 1u);
    rs_put_u32_le(pb + 6u, 1u);
    rs_put_u32_le(pb + 10u, 1u);
    rs_put_u32_le(pb + 14u, 94u); /* pal_off */
    pb[18u] = 1u;                 /* pixel idx 1 */
    rs_put_u64_le(pal_bmp_cache + 94u, 0xfeedfaceULL);
    rs_put_u16_le(pal_bmp_cache + 94u + 8u, 2u);
    rs_put_u32_le(pal_bmp_cache + 94u + 10u, 0x00000000u);
    rs_put_u32_le(pal_bmp_cache + 94u + 14u, 0x00445566u);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = pal_bmp_cache, .size = 112u }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (7u * 8u + 0u) * 4u) == 0xff445566u);

    /* Now reference palette 0xfeedface via PAL_FROM_CACHE at [7,1,8,2) */
    put_rect(pal_bmp_cache + 4, 7, 1, 8, 2);
    pb[1] = RS_SPICE_BITMAP_FLAG_TOP_DOWN | RS_SPICE_BITMAP_FLAG_PAL_FROM_CACHE;
    rs_put_u64_le(pb + 14u, 0xfeedfaceULL);
    pb[22u] = 1u; /* inline pixel right after 8-byte palette_id */
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = pal_bmp_cache, .size = 98u }) == PROVEN_OK);
    P2_ASSERT(rs_get_u32_le(prim->pixels + (7u * 8u + 1u) * 4u) == 0xff445566u);

    uint8_t inv_pal[8];
    rs_put_u64_le(inv_pal, 0xfeedfaceULL);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_INVAL_PALETTE,
        (proven_mem_view_t){ .ptr = inv_pal, .size = sizeof(inv_pal) }) == PROVEN_OK);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_DRAW_COPY,
        (proven_mem_view_t){ .ptr = pal_bmp_cache, .size = 98u }) == PROVEN_ERR_NOT_FOUND);

    /* H-09: Dynamic clip list > 256 (300 rects) */
    size_t big_clip_sz = 20u + 5u + 8u + 4u + 300u * 16u;
    proven_result_mem_mut_t cbm = alloc.alloc_fn(alloc.ctx, big_clip_sz, 8u);
    P2_ASSERT(proven_is_ok(cbm.err));
    uint8_t *cb = cbm.value.ptr;
    memset(cb, 0, big_clip_sz);
    rs_put_u32_le(cb + 0, 0u);
    put_rect(cb + 4, 0, 0, 1, 1);
    cb[20] = RS_SPICE_CLIP_RECTS;
    rs_put_u32_le(cb + 21, 300u);
    put_rect(cb + 25, 0, 0, 1, 1);
    P2_ASSERT(rs_display_handle_msg(
        &st, RS_SPICE_MSG_DISPLAY_COPY_BITS,
        (proven_mem_view_t){ .ptr = cb, .size = big_clip_sz }) == PROVEN_OK);
    alloc.free_fn(alloc.ctx, cb);

    /* H-09: Dynamic GLZ dictionary > 256 entries (260 entries) */
    uint8_t g1[4u + 33u + 4u] = { 0 };
    rs_put_u32_le(g1 + 0, 37u);
    rs_put_u32_le(g1 + 4, 0x4c5a2020u);
    put_u32_be(g1 + 8, 0x00010001u);
    g1[12] = (uint8_t)((1u << 4) | 8u);
    put_u32_be(g1 + 13, 1u);
    put_u32_be(g1 + 17, 1u);
    put_u32_be(g1 + 21, 4u);
    g1[37] = 0u; g1[38] = 1u; g1[39] = 2u; g1[40] = 3u;
    uint8_t gout[4] = { 0 };
    for (uint64_t gid = 1u; gid <= 260u; ++gid) {
        g1[31] = (uint8_t)((gid >> 8) & 0xffu);
        g1[32] = (uint8_t)(gid & 0xffu);
        put_u32_be(g1 + 33, (uint32_t)(gid - 1u));
        P2_ASSERT(rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, gid,
            (proven_mem_view_t){ .ptr = g1, .size = sizeof(g1) }, 0u,
            1u, 1u, &st.glz_dict, gout, sizeof(gout)) == PROVEN_OK);
    }
    P2_ASSERT(rs_glz_dict_find(&st.glz_dict, 1u) != nullptr);
    P2_ASSERT(rs_glz_dict_find(&st.glz_dict, 260u) != nullptr);

    rs_display_destroy(&st);
    return 0;
}

static size_t p2_write_glz_hdr(
    uint8_t *dst,
    uint8_t type_byte,
    uint32_t w,
    uint32_t h,
    uint32_t stride,
    uint64_t glz_id,
    uint32_t win_head_dist) {
    rs_put_u32_le(dst + 0, 0x4c5a2020u);
    put_u32_be(dst + 4, 0x00010001u);
    dst[8] = type_byte;
    put_u32_be(dst + 9, w);
    put_u32_be(dst + 13, h);
    put_u32_be(dst + 17, stride);
    for (int i = 0; i < 8; ++i) {
        dst[21 + i] = (uint8_t)((glz_id >> (56 - i * 8)) & 0xffu);
    }
    put_u32_be(dst + 29, win_head_dist);
    return 33u;
}

static size_t p2_append_glz_rle_len(uint8_t *dst, size_t len) {
    /* Emits pixel_flag=0, pixel_ofs=0, image_flag=0, image_dist=0 (intra-image ofs=1) */
    size_t p = 0u;
    if (len < 7u) {
        dst[p++] = (uint8_t)(len << 5);
    } else {
        dst[p++] = (uint8_t)(7u << 5);
        size_t rem = len - 7u;
        while (rem >= 255u) {
            dst[p++] = 255u;
            rem -= 255u;
        }
        dst[p++] = (uint8_t)rem;
    }
    dst[p++] = 0u;
    dst[p++] = 0u;
    return p;
}

static int test_glz_rgba_longpix_and_plt1(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* 1. Real QEMU libspice-server GLZ LZ_TYPE_RGBA wire vector (2x20, dsize=61, id=2, whd=2, top_down=0) */
    {
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 1024u * 1024u);

        uint8_t ref0_msg[4u + 33u + 1u + 40u * 4u] = { 0 };
        size_t rp = p2_write_glz_hdr(ref0_msg + 4u, (uint8_t)((1u << 4) | 9u), 2u, 20u, 8u, 0u, 0u);
        ref0_msg[4u + rp++] = 31u; /* 32 RGB literals */
        for (uint32_t i = 0u; i < 32u; ++i) {
            ref0_msg[4u + rp++] = (uint8_t)i;
            ref0_msg[4u + rp++] = (uint8_t)(i + 1u);
            ref0_msg[4u + rp++] = (uint8_t)(i + 2u);
        }
        ref0_msg[4u + rp++] = 7u; /* 8 RGB literals */
        for (uint32_t i = 32u; i < 40u; ++i) {
            ref0_msg[4u + rp++] = (uint8_t)i;
            ref0_msg[4u + rp++] = (uint8_t)(i + 1u);
            ref0_msg[4u + rp++] = (uint8_t)(i + 2u);
        }
        ref0_msg[4u + rp++] = 0u; /* 1 alpha literal (0x22) */
        ref0_msg[4u + rp++] = 0x22u;
        rp += p2_append_glz_rle_len(ref0_msg + 4u + rp, 37u); /* 37+2 = 39 repeats of 0x22 */
        rs_put_u32_le(ref0_msg, (uint32_t)rp);
        uint8_t ref0_out[2u * 20u * 4u] = { 0 };
        proven_err_t err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 0u,
            (proven_mem_view_t){ .ptr = ref0_msg, .size = 4u + rp }, 0u,
            2u, 20u, &dict, ref0_out, sizeof(ref0_out));
        P2_ASSERT(err == PROVEN_OK);

        static const uint8_t k_wire_61[61] = {
            0x20, 0x20, 0x5a, 0x4c, 0x00, 0x01, 0x00, 0x01,
            0x09, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
            0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
            0x02, 0x01, 0x32, 0x38, 0x3f, 0x31, 0x37, 0x3f,
            0xe2, 0x1d, 0x00, 0x02, 0x01, 0x22, 0x2a, 0x33,
            0x24, 0x2c, 0x36, 0x01, 0xff, 0xff, 0xe0, 0x1b,
            0x00, 0x00, 0x01, 0xff, 0xff,
        };
        uint8_t msg[4u + sizeof(k_wire_61)];
        rs_put_u32_le(msg, (uint32_t)sizeof(k_wire_61));
        memcpy(msg + 4u, k_wire_61, sizeof(k_wire_61));
        uint8_t out[2u * 20u * 4u] = { 0 };
        bool has_alpha = false;
        err = rs_decode_lz_ex(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 2u,
            (proven_mem_view_t){ .ptr = msg, .size = sizeof(msg) }, 0u,
            2u, 20u, &dict, nullptr, out, sizeof(out), &has_alpha);
        P2_ASSERT(err == PROVEN_OK);
        P2_ASSERT(has_alpha);
        P2_ASSERT(rs_glz_dict_find(&dict, 2u) != nullptr);

        /* Flipped top-down: row 0 = wire px 38,39; row 19 = wire px 0,1; middle = ref0 px 2..37 with alpha 0xff */
        P2_ASSERT(out[0] == 0x22u && out[1] == 0x2au && out[2] == 0x33u && out[3] == 0xffu);
        P2_ASSERT(out[4] == 0x24u && out[5] == 0x2cu && out[6] == 0x36u && out[7] == 0xffu);
        P2_ASSERT(out[19u * 8u + 0u] == 0x32u && out[19u * 8u + 1u] == 0x38u &&
                  out[19u * 8u + 2u] == 0x3fu && out[19u * 8u + 3u] == 0xffu);
        P2_ASSERT(out[19u * 8u + 4u] == 0x31u && out[19u * 8u + 5u] == 0x37u &&
                  out[19u * 8u + 6u] == 0x3fu && out[19u * 8u + 7u] == 0xffu);
        for (uint32_t y = 1u; y <= 18u; ++y) {
            for (uint32_t x = 0u; x < 2u; ++x) {
                uint32_t wire_idx = (19u - y) * 2u + x;
                const uint8_t *px = out + (y * 2u + x) * 4u;
                P2_ASSERT(px[0] == (uint8_t)wire_idx &&
                          px[1] == (uint8_t)(wire_idx + 1u) &&
                          px[2] == (uint8_t)(wire_idx + 2u) &&
                          px[3] == 0xffu);
            }
        }
        rs_glz_dict_reset(alloc, &dict);
    }

    /* 2. GLZ LZ_TYPE_RGBA cross-image alpha back-reference preserves RGB and does NOT force alpha to 0xff */
    {
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 1024u * 1024u);

        uint8_t m1[128] = { 0 };
        size_t p1 = p2_write_glz_hdr(m1 + 4u, (uint8_t)((1u << 4) | 9u), 2u, 2u, 8u, 1u, 0u);
        m1[4u + p1++] = 3u; /* 4 RGB literals */
        for (uint8_t i = 0u; i < 12u; ++i) m1[4u + p1++] = (uint8_t)(0x10u + i);
        m1[4u + p1++] = 3u; /* 4 alpha literals */
        m1[4u + p1++] = 0x10u;
        m1[4u + p1++] = 0x20u;
        m1[4u + p1++] = 0x30u;
        m1[4u + p1++] = 0x40u;
        rs_put_u32_le(m1, (uint32_t)p1);
        uint8_t out1[16] = { 0 };
        P2_ASSERT(rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 1u,
            (proven_mem_view_t){ .ptr = m1, .size = 4u + p1 }, 0u,
            2u, 2u, &dict, out1, sizeof(out1)) == PROVEN_OK);

        uint8_t m2[128] = { 0 };
        size_t p2 = p2_write_glz_hdr(m2 + 4u, (uint8_t)((1u << 4) | 9u), 2u, 2u, 8u, 2u, 1u);
        m2[4u + p2++] = 3u; /* 4 new RGB literals */
        for (uint8_t i = 0u; i < 4u; ++i) {
            m2[4u + p2++] = (uint8_t)(0x50u + i);
            m2[4u + p2++] = (uint8_t)(0x60u + i);
            m2[4u + p2++] = (uint8_t)(0x70u + i);
        }
        /* Alpha GLZ match: len=1 (+2 => 3), pf=0, pixel_ofs=1, image_flag=0, image_dist=1 */
        m2[4u + p2++] = (uint8_t)((1u << 5) | 1u);
        m2[4u + p2++] = 0x00u;
        m2[4u + p2++] = 0x01u;
        m2[4u + p2++] = 0u; /* 1 literal alpha = 0x55 */
        m2[4u + p2++] = 0x55u;
        rs_put_u32_le(m2, (uint32_t)p2);
        uint8_t out2[16] = { 0 };
        P2_ASSERT(rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 2u,
            (proven_mem_view_t){ .ptr = m2, .size = 4u + p2 }, 0u,
            2u, 2u, &dict, out2, sizeof(out2)) == PROVEN_OK);

        const uint8_t exp_a[4] = { 0x20u, 0x30u, 0x40u, 0x55u };
        for (uint8_t i = 0u; i < 4u; ++i) {
            P2_ASSERT(out2[i * 4u + 0u] == (uint8_t)(0x50u + i));
            P2_ASSERT(out2[i * 4u + 1u] == (uint8_t)(0x60u + i));
            P2_ASSERT(out2[i * 4u + 2u] == (uint8_t)(0x70u + i));
            P2_ASSERT(out2[i * 4u + 3u] == exp_a[i]);
        }
        rs_glz_dict_reset(alloc, &dict);
    }

    /* 3. pixel_flag == 1 && long_pix == 1 with image_flag == 0, 1, 2 (image_dist BEFORE long_pix) + truncation */
    {
        const uint32_t bw = 512u, bh = 260u;
        const size_t big_sz = (size_t)bw * (size_t)bh * 4u;
        proven_result_mem_mut_t bm = alloc.alloc_fn(alloc.ctx, big_sz, 16u);
        P2_ASSERT(proven_is_ok(bm.err));
        uint8_t *big_out = bm.value.ptr;

        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 2u * 1024u * 1024u);

        uint8_t m10[640] = { 0 };
        size_t p = p2_write_glz_hdr(m10 + 4u, (uint8_t)((1u << 4) | 8u), bw, bh, bw * 4u, 10u, 0u);
        m10[4u + p++] = 1u; /* 2 literals: idx 0 and idx 1 */
        m10[4u + p++] = 0x11u; m10[4u + p++] = 0x22u; m10[4u + p++] = 0x33u;
        m10[4u + p++] = 0x05u; m10[4u + p++] = 0x06u; m10[4u + p++] = 0x07u;
        p += p2_append_glz_rle_len(m10 + 4u + p, 131073u); /* idx 2..131074 */
        m10[4u + p++] = 3u; /* 4 sentinel literals at idx 131075..131078 */
        m10[4u + p++] = 0xa1u; m10[4u + p++] = 0xb1u; m10[4u + p++] = 0xc1u;
        m10[4u + p++] = 0xa2u; m10[4u + p++] = 0xb2u; m10[4u + p++] = 0xc2u;
        m10[4u + p++] = 0xa3u; m10[4u + p++] = 0xb3u; m10[4u + p++] = 0xc3u;
        m10[4u + p++] = 0xa4u; m10[4u + p++] = 0xb4u; m10[4u + p++] = 0xc4u;
        /* idx 131079: intra-image pf=1, image_flag=0, long_pix=1 -> pixel_ofs=0x20006 (ofs=131079 -> idx 0) */
        m10[4u + p++] = (uint8_t)((1u << 5) | 0x10u | 0x06u);
        m10[4u + p++] = 0x00u;
        m10[4u + p++] = 0x20u; /* image_flag=0, long_pix=1 */
        m10[4u + p++] = 0x01u; /* pixel_ofs[17..24] = 1 */
        p += p2_append_glz_rle_len(m10 + 4u + p, 2040u); /* idx 131080..133119 */
        rs_put_u32_le(m10, (uint32_t)p);

        proven_err_t err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 10u,
            (proven_mem_view_t){ .ptr = m10, .size = 4u + p }, 0u,
            bw, bh, &dict, big_out, big_sz);
        if (err == PROVEN_OK) {
            const uint8_t *px = big_out + 131079u * 4u;
            if (px[0] != 0x11u || px[1] != 0x22u || px[2] != 0x33u || px[3] != 0xffu) {
                err = PROVEN_ERR_INVALID_FORMAT;
            }
        }
        alloc.free_fn(alloc.ctx, big_out);
        if (err != PROVEN_OK) {
            rs_glz_dict_reset(alloc, &dict);
            P2_ASSERT(err == PROVEN_OK);
        }

        /* id=15 (2x1, whd=5): pf=1, image_flag=1, long_pix=1, image_dist=5 BEFORE long_pix=1 */
        uint8_t m15[64] = { 0 };
        size_t p15 = p2_write_glz_hdr(m15 + 4u, (uint8_t)((1u << 4) | 8u), 2u, 1u, 8u, 15u, 5u);
        m15[4u + p15++] = (uint8_t)((2u << 5) | 0x10u | 0x03u);
        m15[4u + p15++] = 0x00u;
        m15[4u + p15++] = 0x60u; /* image_flag=1, long_pix=1 */
        m15[4u + p15++] = 0x05u; /* image_dist = 5 (FIRST) */
        m15[4u + p15++] = 0x01u; /* pixel_ofs[17..24] = 1 (SECOND) -> 0x20003 = 131075 */
        rs_put_u32_le(m15, (uint32_t)p15);
        uint8_t out15[8] = { 0 };
        err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 15u,
            (proven_mem_view_t){ .ptr = m15, .size = 4u + p15 }, 0u,
            2u, 1u, &dict, out15, sizeof(out15));
        if (err != PROVEN_OK ||
            out15[0] != 0xa1u || out15[1] != 0xb1u || out15[2] != 0xc1u || out15[3] != 0xffu ||
            out15[4] != 0xa2u || out15[5] != 0xb2u || out15[6] != 0xc2u || out15[7] != 0xffu) {
            rs_glz_dict_reset(alloc, &dict);
            P2_ASSERT(err == PROVEN_OK);
            P2_ASSERT(false);
        }

        /* id=268 (2x1, whd=260): pf=1, image_flag=2, long_pix=1, image_dist=0x0102 (258) BEFORE long_pix=1 */
        uint8_t m268[64] = { 0 };
        size_t p268 = p2_write_glz_hdr(m268 + 4u, (uint8_t)((1u << 4) | 8u), 2u, 1u, 8u, 268u, 260u);
        m268[4u + p268++] = (uint8_t)((2u << 5) | 0x10u | 0x05u);
        m268[4u + p268++] = 0x00u;
        m268[4u + p268++] = 0xa0u; /* image_flag=2, long_pix=1 */
        m268[4u + p268++] = 0x02u; /* image_dist lo */
        m268[4u + p268++] = 0x01u; /* image_dist hi -> 258 (268 - 258 = 10) */
        m268[4u + p268++] = 0x01u; /* pixel_ofs[17..24] = 1 -> 0x20005 = 131077 */
        rs_put_u32_le(m268, (uint32_t)p268);
        uint8_t out268[8] = { 0 };
        err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 268u,
            (proven_mem_view_t){ .ptr = m268, .size = 4u + p268 }, 0u,
            2u, 1u, &dict, out268, sizeof(out268));
        if (err != PROVEN_OK ||
            out268[0] != 0xa3u || out268[1] != 0xb3u || out268[2] != 0xc3u || out268[3] != 0xffu ||
            out268[4] != 0xa4u || out268[5] != 0xb4u || out268[6] != 0xc4u || out268[7] != 0xffu) {
            rs_glz_dict_reset(alloc, &dict);
            P2_ASSERT(err == PROVEN_OK);
            P2_ASSERT(false);
        }

        /* Dropping trailing long_pix byte must fail with PROVEN_ERR_INVALID_FORMAT */
        uint8_t m_trunc[64] = { 0 };
        memcpy(m_trunc, m268, 4u + p268 - 1u);
        rs_put_u32_le(m_trunc, (uint32_t)(p268 - 1u));
        err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 269u,
            (proven_mem_view_t){ .ptr = m_trunc, .size = 4u + p268 - 1u }, 0u,
            2u, 1u, &dict, out268, sizeof(out268));
        rs_glz_dict_reset(alloc, &dict);
        P2_ASSERT(err == PROVEN_ERR_INVALID_FORMAT);
    }

    /* 4. Evict-before-insert budget check */
    {
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 32u); /* fits exactly two 2x2 (16-byte) images */
        uint8_t out[16] = { 0 };

        uint8_t m1[64] = { 0 };
        size_t p1 = p2_write_glz_hdr(m1 + 4u, (uint8_t)((1u << 4) | 8u), 2u, 2u, 8u, 1u, 0u);
        m1[4u + p1++] = 0u; m1[4u + p1++] = 1u; m1[4u + p1++] = 2u; m1[4u + p1++] = 3u;
        p1 += p2_append_glz_rle_len(m1 + 4u + p1, 3u);
        rs_put_u32_le(m1, (uint32_t)p1);
        P2_ASSERT(rs_decode_lz(alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 1u,
                               (proven_mem_view_t){ .ptr = m1, .size = 4u + p1 },
                               0u, 2u, 2u, &dict, out, sizeof(out)) == PROVEN_OK);

        uint8_t m2[64] = { 0 };
        size_t p2 = p2_write_glz_hdr(m2 + 4u, (uint8_t)((1u << 4) | 8u), 2u, 2u, 8u, 2u, 1u);
        m2[4u + p2++] = 0u; m2[4u + p2++] = 9u; m2[4u + p2++] = 8u; m2[4u + p2++] = 7u;
        p2 += p2_append_glz_rle_len(m2 + 4u + p2, 3u);
        rs_put_u32_le(m2, (uint32_t)p2);
        P2_ASSERT(rs_decode_lz(alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 2u,
                               (proven_mem_view_t){ .ptr = m2, .size = 4u + p2 },
                               0u, 2u, 2u, &dict, out, sizeof(out)) == PROVEN_OK);

        /* id=3 (whd=1 -> min_keep=2) references id=2; evicting id=1 first keeps id=2 and id=3 within 32B */
        uint8_t m3[64] = { 0 };
        size_t p3 = p2_write_glz_hdr(m3 + 4u, (uint8_t)((1u << 4) | 8u), 2u, 2u, 8u, 3u, 1u);
        m3[4u + p3++] = (uint8_t)(4u << 5); /* len=4, pf=0, pixel_ofs=0 */
        m3[4u + p3++] = 0x00u;
        m3[4u + p3++] = 0x01u; /* image_dist=1 -> id=2 */
        rs_put_u32_le(m3, (uint32_t)p3);
        proven_err_t err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 3u,
            (proven_mem_view_t){ .ptr = m3, .size = 4u + p3 },
            0u, 2u, 2u, &dict, out, sizeof(out));
        bool ok = (err == PROVEN_OK &&
                   rs_glz_dict_find(&dict, 1u) == nullptr &&
                   rs_glz_dict_find(&dict, 2u) != nullptr &&
                   rs_glz_dict_find(&dict, 3u) != nullptr &&
                   dict.total_bytes == 32u);
        rs_glz_dict_reset(alloc, &dict);
        P2_ASSERT(ok);
    }

    /* 5. Plain LZ_RGB LZ_TYPE_RGBA uses plain LZ ONE_BYTE alpha match (3 bytes: 1 lit + 2 match bytes) */
    {
        uint8_t lz[64] = { 0 };
        uint8_t *hb = lz + 4u;
        rs_put_u32_le(hb + 0, 0x4c5a2020u);
        put_u32_be(hb + 4, 0x00010001u);
        put_u32_be(hb + 8, 9u); /* RS_LZ_TYPE_RGBA */
        put_u32_be(hb + 12, 2u);
        put_u32_be(hb + 16, 2u);
        put_u32_be(hb + 20, 8u);
        put_u32_be(hb + 24, 0u); /* top_down = 0 */
        size_t lp = 28u;
        hb[lp++] = 3u; /* 4 RGB literals */
        for (uint8_t i = 0u; i < 4u; ++i) {
            hb[lp++] = (uint8_t)(10u + i);
            hb[lp++] = (uint8_t)(20u + i);
            hb[lp++] = (uint8_t)(30u + i);
        }
        hb[lp++] = 0u; hb[lp++] = 0x77u; /* 1 alpha literal */
        hb[lp++] = (uint8_t)(1u << 5); hb[lp++] = 0x00u; /* plain LZ ONE_BYTE: len=1+2=3, ofs=1 */
        rs_put_u32_le(lz, (uint32_t)lp);

        uint8_t out[16] = { 0 };
        bool has_alpha = false;
        P2_ASSERT(rs_decode_lz_ex(
            alloc, RS_SPICE_IMAGE_TYPE_LZ_RGB, 0u,
            (proven_mem_view_t){ .ptr = lz, .size = 4u + lp }, 0u,
            2u, 2u, nullptr, nullptr, out, sizeof(out), &has_alpha) == PROVEN_OK);
        P2_ASSERT(has_alpha);
        /* top_down=0: row 0 = wire px 2,3; row 1 = wire px 0,1 */
        P2_ASSERT(out[0] == 12u && out[1] == 22u && out[2] == 32u && out[3] == 0x77u);
        P2_ASSERT(out[4] == 13u && out[5] == 23u && out[6] == 33u && out[7] == 0x77u);
        P2_ASSERT(out[8] == 10u && out[9] == 20u && out[10] == 30u && out[11] == 0x77u);
        P2_ASSERT(out[12] == 11u && out[13] == 21u && out[14] == 31u && out[15] == 0x77u);
    }

    /* 6. Palette-less 1-bit LZ_PLT (PLT1_BE and PLT1_LE with pal_off=0) */
    {
        for (uint32_t lt = 1u; lt <= 2u; ++lt) { /* 1=PLT1_LE, 2=PLT1_BE */
            uint8_t msg[5u + 4u + 28u + 2u] = { 0 };
            msg[0] = 0u; /* flags */
            rs_put_u32_le(msg + 1, 30u); /* data_size */
            rs_put_u32_le(msg + 5, 0u);  /* pal_off = 0 (num_pal = 0) */
            uint8_t *b = msg + 9u;
            rs_put_u32_le(b + 0, 0x4c5a2020u);
            put_u32_be(b + 4, 0x00010001u);
            put_u32_be(b + 8, lt);
            put_u32_be(b + 12, 4u);
            put_u32_be(b + 16, 1u);
            put_u32_be(b + 20, 1u);
            put_u32_be(b + 24, 1u);
            b[28] = 0u; /* 1 literal byte */
            b[29] = (lt == 2u) ? 0xa0u : 0x05u; /* bits 1,0,1,0 */

            uint8_t out[16] = { 0 };
            P2_ASSERT(rs_decode_lz(
                alloc, RS_SPICE_IMAGE_TYPE_LZ_PLT, 0u,
                (proven_mem_view_t){ .ptr = msg, .size = sizeof(msg) }, 0u,
                4u, 1u, nullptr, out, sizeof(out)) == PROVEN_OK);
            P2_ASSERT(rs_get_u32_le(out + 0u) == 0xffffffffu);
            P2_ASSERT(rs_get_u32_le(out + 4u) == 0xff000000u);
            P2_ASSERT(rs_get_u32_le(out + 8u) == 0xffffffffu);
            P2_ASSERT(rs_get_u32_le(out + 12u) == 0xff000000u);
        }
    }

    return 0;
}

static int test_glz_dict_window_and_hash(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* 1. Window/headroom contract configured by rs_display_init */
    {
        rs_display_state_t st;
        rs_display_init(&st, alloc, 0u);
        bool ok = (RS_DISPLAY_GLZ_WINDOW_PIXELS > 0u &&
                   RS_DISPLAY_GLZ_WINDOW_PIXELS <= (1u << 25) &&
                   RS_DISPLAY_GLZ_DICT_MAX_BYTES >= (size_t)RS_DISPLAY_GLZ_WINDOW_PIXELS * 6u &&
                   RS_GLZ_HIST_MAX_SLOTS >= 16384u &&
                   st.glz_dict.max_bytes == RS_DISPLAY_GLZ_DICT_MAX_BYTES &&
                   st.glz_dict.count == 0u &&
                   st.glz_dict.total_bytes == 0u);
        rs_display_destroy(&st);
        P2_ASSERT(ok);
    }

    /* 2. Open-addressed hash collision, wraparound, backward-shift eviction, and ID replace */
    {
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 1024u * 1024u);
        const uint64_t ids[] = { 255u, 511u, 767u, 0u, 256u, 512u };
        uint8_t out[4] = { 0 };
        for (size_t i = 0u; i < 6u; ++i) {
            uint8_t m[64] = { 0 };
            size_t p = p2_write_glz_hdr(m + 4u, (uint8_t)((1u << 4) | 8u), 1u, 1u, 4u, ids[i], 1000u);
            m[4u + p++] = 0u;
            m[4u + p++] = (uint8_t)(10u + i);
            m[4u + p++] = (uint8_t)(20u + i);
            m[4u + p++] = (uint8_t)(30u + i);
            rs_put_u32_le(m, (uint32_t)p);
            P2_ASSERT(rs_decode_lz(
                alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, ids[i],
                (proven_mem_view_t){ .ptr = m, .size = 4u + p }, 0u,
                1u, 1u, &dict, out, sizeof(out)) == PROVEN_OK);
        }
        P2_ASSERT(dict.count == 6u && dict.total_bytes == 24u);

        /* Trigger win_head_dist eviction: id=1500, whd=1000 -> min_keep=500 (evicts 0, 255, 256) */
        {
            uint8_t m[64] = { 0 };
            size_t p = p2_write_glz_hdr(m + 4u, (uint8_t)((1u << 4) | 8u), 1u, 1u, 4u, 1500u, 1000u);
            m[4u + p++] = 0u;
            m[4u + p++] = 0xaau; m[4u + p++] = 0xbbu; m[4u + p++] = 0xccu;
            rs_put_u32_le(m, (uint32_t)p);
            P2_ASSERT(rs_decode_lz(
                alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 1500u,
                (proven_mem_view_t){ .ptr = m, .size = 4u + p }, 0u,
                1u, 1u, &dict, out, sizeof(out)) == PROVEN_OK);
        }
        bool ok = (dict.count == 4u && dict.total_bytes == 16u &&
                   rs_glz_dict_find(&dict, 0u) == nullptr &&
                   rs_glz_dict_find(&dict, 255u) == nullptr &&
                   rs_glz_dict_find(&dict, 256u) == nullptr);
        const rs_glz_entry_t *e511 = rs_glz_dict_find(&dict, 511u);
        const rs_glz_entry_t *e767 = rs_glz_dict_find(&dict, 767u);
        const rs_glz_entry_t *e512 = rs_glz_dict_find(&dict, 512u);
        const rs_glz_entry_t *e1500 = rs_glz_dict_find(&dict, 1500u);
        ok = ok && e511 != nullptr && e511->bgra[0] == 11u &&
                   e767 != nullptr && e767->bgra[0] == 12u &&
                   e512 != nullptr && e512->bgra[0] == 15u &&
                   e1500 != nullptr && e1500->bgra[0] == 0xaau;

        /* Replace existing ID 511 without changing count/total_bytes */
        {
            uint8_t m[64] = { 0 };
            size_t p = p2_write_glz_hdr(m + 4u, (uint8_t)((1u << 4) | 8u), 1u, 1u, 4u, 511u, 1000u);
            m[4u + p++] = 0u;
            m[4u + p++] = 0x55u; m[4u + p++] = 0x66u; m[4u + p++] = 0x77u;
            rs_put_u32_le(m, (uint32_t)p);
            P2_ASSERT(rs_decode_lz(
                alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 511u,
                (proven_mem_view_t){ .ptr = m, .size = 4u + p }, 0u,
                1u, 1u, &dict, out, sizeof(out)) == PROVEN_OK);
        }
        e511 = rs_glz_dict_find(&dict, 511u);
        ok = ok && dict.count == 4u && dict.total_bytes == 16u &&
                   e511 != nullptr && e511->bgra[0] == 0x55u && e511->bgra[1] == 0x66u && e511->bgra[2] == 0x77u;
        rs_glz_dict_reset(alloc, &dict);
        P2_ASSERT(ok && dict.count == 0u && dict.total_bytes == 0u);
    }

    /* 3. High-slot growth (> 4096 entries) with rehash and cross-image ref at image_dist=5000 */
    {
        rs_glz_dict_t dict;
        rs_glz_dict_init(&dict, 1024u * 1024u);
        uint8_t out[4] = { 0 };
        for (uint64_t gid = 1u; gid <= 5000u; ++gid) {
            uint8_t m[64] = { 0 };
            size_t p = p2_write_glz_hdr(m + 4u, (uint8_t)((1u << 4) | 8u), 1u, 1u, 4u, gid, 5000u);
            m[4u + p++] = 0u;
            m[4u + p++] = (uint8_t)(gid & 0xffu);
            m[4u + p++] = (uint8_t)((gid >> 8) & 0xffu);
            m[4u + p++] = 0x33u;
            rs_put_u32_le(m, (uint32_t)p);
            P2_ASSERT(rs_decode_lz(
                alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, gid,
                (proven_mem_view_t){ .ptr = m, .size = 4u + p }, 0u,
                1u, 1u, &dict, out, sizeof(out)) == PROVEN_OK);
        }
        bool ok = (dict.count == 5000u &&
                   rs_glz_dict_find(&dict, 1u) != nullptr &&
                   rs_glz_dict_find(&dict, 2500u) != nullptr &&
                   rs_glz_dict_find(&dict, 5000u) != nullptr);

        /* Decode id=5001 referencing id=1 (image_dist=5000 = 8 + (0x4e << 6)) */
        uint8_t mref[64] = { 0 };
        size_t pref = p2_write_glz_hdr(mref + 4u, (uint8_t)((1u << 4) | 8u), 1u, 1u, 4u, 5001u, 5000u);
        mref[4u + pref++] = (uint8_t)(1u << 5); /* len=1, pf=0, pixel_ofs=0 */
        mref[4u + pref++] = 0x00u;
        mref[4u + pref++] = (uint8_t)((1u << 6) | 8u); /* image_flag=1, low 6 bits=8 */
        mref[4u + pref++] = 0x4eu; /* high bits=78 -> 8 + 78*64 = 5000 */
        rs_put_u32_le(mref, (uint32_t)pref);
        proven_err_t err = rs_decode_lz(
            alloc, RS_SPICE_IMAGE_TYPE_GLZ_RGB, 5001u,
            (proven_mem_view_t){ .ptr = mref, .size = 4u + pref }, 0u,
            1u, 1u, &dict, out, sizeof(out));
        ok = ok && (err == PROVEN_OK && out[0] == 1u && out[1] == 0u && out[2] == 0x33u && out[3] == 0xffu);
        rs_glz_dict_reset(alloc, &dict);
        P2_ASSERT(ok && dict.count == 0u && dict.total_bytes == 0u);
    }

    return 0;
}

static proven_err_t p2_mock_jpeg_index(
    void *ctx, proven_mem_view_t jpeg, uint32_t w, uint32_t h, uint8_t *out, size_t out_size) {
    (void)ctx;
    if (jpeg.size < 1u || out_size < (size_t)w * h * 4u) return PROVEN_ERR_INVALID_FORMAT;
    for (uint32_t i = 0u; i < w * h; ++i) rs_put_u32_le(out + (size_t)i * 4u, (i + 1u) * 0x000107u);  /* alpha 0 */
    return PROVEN_OK;
}

typedef struct {
    rs_display_state_t st;
    pthread_mutex_t    mu;
    atomic_bool        stop;
    int                action;        /* what happens to the state while the frame is decoded */
    unsigned           reads;
    unsigned           bad_reads;
} p2_unlock_t;

static void p2_unlock(void *c) { pthread_mutex_unlock((pthread_mutex_t *)c); }
static void p2_lock(void *c) { pthread_mutex_lock((pthread_mutex_t *)c); }

/* Fills the frame with the payload byte; the lock must be free here. */
static proven_err_t p2_unlocked_jpeg(void *ctx, proven_mem_view_t jpeg, uint32_t w, uint32_t h, uint8_t *out, size_t n) {
    p2_unlock_t *u = (p2_unlock_t *)ctx;
    (void)w; (void)h;
    memset(out, jpeg.ptr[0], n / 2u);
    pthread_mutex_lock(&u->mu);       /* deadlocks if the caller still holds it */
    uint8_t m[20] = { 0 };
    proven_mem_view_t mv = { .ptr = m, .size = 4u };
    if (u->action == 1) (void)rs_display_handle_msg(&u->st, RS_SPICE_MSG_DISPLAY_STREAM_DESTROY, mv);
    if (u->action == 2) (void)rs_display_handle_msg(&u->st, RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY, mv);
    if (u->action == 3) (void)rs_display_handle_msg(&u->st, RS_SPICE_MSG_DISPLAY_RESET, mv);
    pthread_mutex_unlock(&u->mu);
    memset(out + n / 2u, jpeg.ptr[0], n - n / 2u);
    return PROVEN_OK;
}

/* A painter: every picture it sees is one whole frame, never half of two. */
static void *p2_reader(void *arg) {
    p2_unlock_t *u = (p2_unlock_t *)arg;
    while (!atomic_load(&u->stop)) {
        pthread_mutex_lock(&u->mu);
        const rs_surface_t *p = rs_display_primary(&u->st);
        for (size_t i = 4u; i + 1u < p->pixels_size; ++i) {
            if ((i & 3u) != 3u && p->pixels[i] != p->pixels[0]) { ++u->bad_reads; break; }
        }
        ++u->reads;
        pthread_mutex_unlock(&u->mu);
    }
    return nullptr;
}

static int test_stream_decode_unlocked(void) {
    static p2_unlock_t u;
    for (int action = 0; action < 4; ++action) {
        memset(&u, 0, sizeof(u));
        P2_ASSERT(pthread_mutex_init(&u.mu, nullptr) == 0);
        rs_display_init(&u.st, proven_heap_allocator(), 1024u * 1024u);
        u.st.decode_jpeg_fn = p2_unlocked_jpeg;
        u.st.cb_ctx = &u;
        u.st.unlock_fn = p2_unlock;
        u.st.lock_fn = p2_lock;
        u.st.lock_ctx = &u.mu;
        u.action = action;
        uint8_t sc[20] = { 0 }, c[51] = { 0 }, d[13] = { 0 };
        rs_put_u32_le(sc + 4, 64u);
        rs_put_u32_le(sc + 8, 48u);
        rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
        rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
        P2_ASSERT(rs_display_handle_msg(&u.st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
            (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);
        c[8] = 1u;
        c[9] = RS_SPICE_VIDEO_CODEC_MJPEG;
        rs_put_u32_le(c + 18, 64u);
        rs_put_u32_le(c + 22, 48u);
        put_rect(c + 34, 0, 0, 48, 64);
        P2_ASSERT(rs_display_handle_msg(&u.st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
            (proven_mem_view_t){ .ptr = c, .size = sizeof(c) }) == PROVEN_OK);
        rs_put_u32_le(d + 8, 1u);
        pthread_t th;
        if (action == 0) P2_ASSERT(pthread_create(&th, nullptr, p2_reader, &u) == 0);
        for (unsigned f = 1u; f <= (action == 0 ? 200u : 2u); ++f) {
            d[12] = (uint8_t)f;
            pthread_mutex_lock(&u.mu);
            proven_err_t err = rs_display_handle_msg(&u.st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
                (proven_mem_view_t){ .ptr = d, .size = sizeof(d) });
            pthread_mutex_unlock(&u.mu);
            P2_ASSERT(err == PROVEN_OK);
        }
        if (action == 0) {
            atomic_store(&u.stop, true);
            pthread_join(th, nullptr);
            P2_ASSERT(u.bad_reads == 0u && u.st.stats.stream_frames == 200u);
        } else {
            P2_ASSERT(u.st.stats.stream_frames == 0u);
        }
        rs_display_destroy(&u.st);
        pthread_mutex_destroy(&u.mu);
    }
    return 0;
}

static uint64_t p2_ms;
static uint64_t p2_now_ms(void) { return p2_ms; }

static proven_err_t p2_report_frame(rs_display_state_t *st, uint32_t mm_time) {
    uint8_t d[13] = { 0 };
    rs_put_u32_le(d + 4, mm_time);
    rs_put_u32_le(d + 8, 1u);
    return rs_display_handle_msg(st, RS_SPICE_MSG_DISPLAY_STREAM_DATA, (proven_mem_view_t){ .ptr = d, .size = sizeof(d) });
}

/* STREAM_REPORT: only when asked, at the window, the timeout or three late frames; wrapping clock. */
static int test_stream_report(void) {
    rs_display_state_t st;
    rs_display_init(&st, proven_heap_allocator(), 1024u * 1024u);
    st.decode_jpeg_fn = p2_mock_jpeg_index;
    st.now_ms_fn = p2_now_ms;
    rs_mm_clock_t clk = { 0 };
    st.mm_clock = &clk;
    rs_stream_report_t r;
    uint8_t c[51] = { 0 }, a[16] = { 0 };
    c[9] = RS_SPICE_VIDEO_CODEC_MJPEG;
    rs_put_u32_le(c + 18, 4u);
    rs_put_u32_le(c + 22, 4u);
    proven_mem_view_t cv = { .ptr = c, .size = sizeof(c) }, av = { .ptr = a, .size = sizeof(a) };
    P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE, cv) == PROVEN_OK);
    p2_ms = 0x500000010ull;                        /* local time past 32 bits */
    rs_mm_clock_set(&clk, 0xfffffff0u, p2_ms);     /* the server's clock wraps during the test */
    for (int i = 0; i < 10; ++i) P2_ASSERT(p2_report_frame(&st, 1u) == PROVEN_OK);
    P2_ASSERT(!rs_display_take_stream_report(&st, &r));      /* not asked */

    rs_put_u32_le(a + 4, 77u);
    rs_put_u32_le(a + 8, 5u);
    rs_put_u32_le(a + 12, 1000u);
    P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_ACTIVATE_REPORT, av) == PROVEN_OK);
    for (uint32_t i = 0u; i < 5u; ++i) {           /* each 20 ms ahead of the clock, across the wrap */
        P2_ASSERT(!rs_display_take_stream_report(&st, &r));
        P2_ASSERT(p2_report_frame(&st, 0xfffffff0u + i * 10u + 20u) == PROVEN_OK);
        p2_ms += 10u;
    }
    P2_ASSERT(rs_display_take_stream_report(&st, &r) && !rs_display_take_stream_report(&st, &r));
    P2_ASSERT(r.unique_id == 77u && r.num_frames == 5u && r.num_drops == 0u && r.last_frame_delay == 20);
    P2_ASSERT(r.start_mm_time == 4u && r.end_mm_time == 44u);

    uint32_t clock = 0u;
    P2_ASSERT(rs_mm_clock_get(&clk, p2_ms, &clock));
    for (int i = 0; i < 3; ++i) P2_ASSERT(p2_report_frame(&st, clock - 40u) == PROVEN_OK);   /* late */
    P2_ASSERT(rs_display_take_stream_report(&st, &r) && r.num_frames == 3u && r.num_drops == 3u && r.last_frame_delay == -40);

    P2_ASSERT(p2_report_frame(&st, 0u) == PROVEN_OK);        /* a frame without a time is not late */
    p2_ms += 1000u;
    P2_ASSERT(p2_report_frame(&st, clock + 1003u) == PROVEN_OK);
    P2_ASSERT(rs_display_take_stream_report(&st, &r) && r.num_frames == 2u && r.num_drops == 0u && r.last_frame_delay == 3);

    uint8_t w[RS_STREAM_REPORT_BYTES];
    rs_stream_report_encode(&(rs_stream_report_t){ 1u, 2u, 3u, 4u, 5u, 6u, -7 }, w);
    for (uint32_t i = 0u; i < 6u; ++i) P2_ASSERT(rs_get_u32_le(w + i * 4u) == i + 1u);
    P2_ASSERT(rs_get_u32_le(w + 24) == (uint32_t)-7 && rs_get_u32_le(w + 28) == UINT32_MAX);

    /* A stream made again under the same id starts without reports; a cut message is refused. */
    P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE, cv) == PROVEN_OK);
    for (int i = 0; i < 5; ++i) P2_ASSERT(p2_report_frame(&st, 1u) == PROVEN_OK);
    P2_ASSERT(!rs_display_take_stream_report(&st, &r));
    av.size = 15u;
    P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_ACTIVATE_REPORT, av) == PROVEN_ERR_INVALID_FORMAT);
    rs_display_destroy(&st);
    return 0;
}

/* Every MJPEG placement (size, scale, crop, clip, off-screen, bottom-up) against the plain
 * per-pixel rule, and as many live streams as spice-server opens (NUM_STREAMS = 50). */
static int test_stream_blit_matches_reference(void) {
    enum { SW = 37, SH = 23 };
    static const int32_t boxes[][4] = {   /* top, left, bottom, right */
        { 2, 3, 13, 20 }, { 0, 0, 11, 17 }, { -4, -5, 7, 12 }, { 15, 30, 26, 47 },
        { 0, 0, 23, 37 }, { 1, 2, 6, 9 }, { -9, -7, 40, 61 }, { 3, 3, 4, 4 },
    };
    static const uint32_t srcs[][2] = { { 17u, 11u }, { 16u, 10u }, { 9u, 5u }, { 1u, 1u } };
    const uint32_t w = 17u, h = 11u;
    rs_display_state_t st;
    rs_display_init(&st, proven_heap_allocator(), 1024u * 1024u);
    st.decode_jpeg_fn = p2_mock_jpeg_index;
    uint8_t sc[20] = { 0 };
    rs_put_u32_le(sc + 4, SW);
    rs_put_u32_le(sc + 8, SH);
    rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
    P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);
    uint8_t *px = rs_display_primary(&st)->pixels;

    for (size_t b = 0u; b < sizeof(boxes) / sizeof(boxes[0]); ++b) {
        for (size_t si = 0u; si < 4u; ++si) {
            for (unsigned mode = 0u; mode < 4u; ++mode) {
                bool down = (mode & 1u) != 0u, clip = (mode & 2u) != 0u;
                const int32_t *bx = boxes[b];
                uint8_t c[87] = { 0 };
                rs_put_u32_le(c + 4, 49u);
                c[8] = down ? 1u : 0u;
                c[9] = RS_SPICE_VIDEO_CODEC_MJPEG;
                rs_put_u32_le(c + 18, w);
                rs_put_u32_le(c + 22, h);
                rs_put_u32_le(c + 26, srcs[si][0]);
                rs_put_u32_le(c + 30, srcs[si][1]);
                put_rect(c + 34, bx[0], bx[1], bx[2], bx[3]);
                c[50] = clip ? RS_SPICE_CLIP_RECTS : RS_SPICE_CLIP_NONE;
                rs_put_u32_le(c + 51, 2u);
                put_rect(c + 55, 1, 1, 9, 8);
                put_rect(c + 71, 5, 11, 30, 33);
                P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
                    (proven_mem_view_t){ .ptr = c, .size = clip ? 87u : 51u }) == PROVEN_OK);
                memset(px, 0x5a, (size_t)SW * SH * 4u);
                uint8_t d[13] = { 0 };
                rs_put_u32_le(d, 49u);
                rs_put_u32_le(d + 8, 1u);
                P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_DATA,
                    (proven_mem_view_t){ .ptr = d, .size = sizeof(d) }) == PROVEN_OK);
                for (int32_t y = 0; y < SH; ++y) {
                    for (int32_t x = 0; x < SW; ++x) {
                        uint32_t want = 0x5a5a5a5au;
                        bool in = y >= bx[0] && y < bx[2] && x >= bx[1] && x < bx[3];
                        if (clip) in = in && ((y >= 1 && y < 9 && x >= 1 && x < 8) ||
                                              (y >= 5 && y < 30 && x >= 11 && x < 33));
                        if (in) {
                            uint32_t sy = (uint32_t)(y - bx[0]) * srcs[si][1] / (uint32_t)(bx[2] - bx[0]);
                            uint32_t sx = (uint32_t)(x - bx[1]) * srcs[si][0] / (uint32_t)(bx[3] - bx[1]);
                            if (!down) sy = h - 1u - sy;
                            want = ((sy * w + sx + 1u) * 0x000107u) | 0xff000000u;
                        }
                        P2_ASSERT(rs_get_u32_le(px + ((size_t)y * SW + (size_t)x) * 4u) == want);
                    }
                }
            }
        }
    }

    uint8_t c[51] = { 0 };
    c[9] = RS_SPICE_VIDEO_CODEC_MJPEG;
    rs_put_u32_le(c + 18, w);
    rs_put_u32_le(c + 22, h);
    for (uint32_t id = 0u; id < 50u; ++id) {
        rs_put_u32_le(c + 4, id);
        P2_ASSERT(rs_display_handle_msg(&st, RS_SPICE_MSG_DISPLAY_STREAM_CREATE,
            (proven_mem_view_t){ .ptr = c, .size = sizeof(c) }) == PROVEN_OK);
    }
    rs_display_destroy(&st);
    return 0;
}

int test_p2_run_all(void) {
    if (test_surface_lifecycle_and_fills() != 0) return 1;
    if (test_draw_copy_bitmap_cache_and_clip() != 0) return 1;
    if (test_lz_lz4_and_quic_bounds() != 0) return 1;
    if (test_display_mode_msg_list_transparent_and_lz_rgba() != 0) return 1;
    if (test_stream_v2_create_clip_and_crop() != 0) return 1;
    if (test_stream_bottom_up_and_inline_clip() != 0) return 1;
    if (test_stream_blit_matches_reference() != 0) return 1;
    if (test_stream_decode_unlocked() != 0) return 1;
    if (test_stream_report() != 0) return 1;
    if (test_codec_v2_lz_glz_lz4_and_alpha() != 0) return 1;
    if (test_glz_rgba_longpix_and_plt1() != 0) return 1;
    if (test_glz_dict_window_and_hash() != 0) return 1;
    if (test_quic_v2_roundtrip_all_formats() != 0) return 1;
    if (test_display_batch1b_draw_qmask_cache_and_limits() != 0) return 1;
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
