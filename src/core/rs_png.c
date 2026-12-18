/* SPDX-License-Identifier: MIT */
#include "rs_png.h"

#include "proven/deflate.h"
#include "proven/hash.h"

#include <string.h>

static void rs_png_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* length, type, data, CRC over type and data */
static proven_err_t rs_png_chunk(proven_allocator_t alloc, proven_u8str_t *out, const char type[4],
                                 const uint8_t *data, size_t size) {
    if (size > 0x7fffffffu) return PROVEN_ERR_OUT_OF_BOUNDS;
    uint8_t head[8];
    rs_png_be32(head, (uint32_t)size);
    memcpy(head + 4, type, 4u);
    proven_u32 crc = proven_crc32_update(0u, (proven_mem_view_t){ .ptr = head + 4, .size = 4u });
    if (size > 0u) crc = proven_crc32_update(crc, (proven_mem_view_t){ .ptr = data, .size = size });
    uint8_t tail[4];
    rs_png_be32(tail, crc);
    proven_err_t err = proven_u8str_append_grow(alloc, out, (proven_u8str_view_t){ .ptr = head, .size = 8u });
    if (proven_is_ok(err) && size > 0u) err = proven_u8str_append_grow(alloc, out, (proven_u8str_view_t){ .ptr = data, .size = size });
    if (proven_is_ok(err)) err = proven_u8str_append_grow(alloc, out, (proven_u8str_view_t){ .ptr = tail, .size = 4u });
    return err;
}

proven_err_t rs_png_encode_bgrx(
    proven_allocator_t alloc,
    const uint8_t *pixels, uint32_t width, uint32_t height, size_t stride,
    uint32_t x, uint32_t y, uint32_t w, uint32_t h,
    proven_u8str_t *out) {
    if (out == nullptr || pixels == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    if (w == 0u || h == 0u || x >= width || y >= height || w > width - x || h > height - y) return PROVEN_ERR_INVALID_ARG;
    if (stride < (size_t)width * 4u || w > 16384u || h > 16384u) return PROVEN_ERR_INVALID_ARG;

    /* Raw scanlines: a filter byte (0, none... 1, Sub) and RGB. Sub keeps flat areas small. */
    size_t row = (size_t)w * 3u + 1u;
    size_t raw_n = row * h;
    proven_result_mem_mut_t raw = alloc.alloc_fn(alloc.ctx, raw_n, 1u);
    if (!proven_is_ok(raw.err)) return raw.err;
    uint8_t *r = raw.value.ptr;
    for (uint32_t j = 0u; j < h; ++j) {
        const uint8_t *src = pixels + (size_t)(y + j) * stride + (size_t)x * 4u;
        uint8_t *d = r + (size_t)j * row;
        d[0] = 1u;
        uint8_t pr = 0u, pg = 0u, pb = 0u;
        for (uint32_t i = 0u; i < w; ++i) {
            uint8_t b = src[i * 4u + 0u], g = src[i * 4u + 1u], rr = src[i * 4u + 2u];
            d[1u + i * 3u + 0u] = (uint8_t)(rr - pr);
            d[1u + i * 3u + 1u] = (uint8_t)(g - pg);
            d[1u + i * 3u + 2u] = (uint8_t)(b - pb);
            pr = rr; pg = g; pb = b;
        }
    }
    proven_deflate_options_t opt = { .alloc = alloc, .format = PROVEN_DEFLATE_ZLIB, .level = 6 };
    size_t zcap = proven_deflate_bound(PROVEN_DEFLATE_ZLIB, raw_n);
    proven_result_mem_mut_t z = alloc.alloc_fn(alloc.ctx, zcap, 1u);
    if (!proven_is_ok(z.err)) {
        alloc.free_fn(alloc.ctx, raw.value.ptr);
        return z.err;
    }
    proven_size_t zn = 0u;
    proven_err_t err = proven_deflate_all(&opt, (proven_mem_view_t){ .ptr = r, .size = raw_n },
                                          (proven_mem_mut_t){ .ptr = z.value.ptr, .size = zcap }, &zn);
    alloc.free_fn(alloc.ctx, raw.value.ptr);

    proven_u8str_t s = { 0 };
    static const uint8_t k_sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
    uint8_t ihdr[13];
    rs_png_be32(ihdr, w);
    rs_png_be32(ihdr + 4, h);
    ihdr[8] = 8u;    /* bit depth */
    ihdr[9] = 2u;    /* truecolour */
    ihdr[10] = 0u;   /* deflate */
    ihdr[11] = 0u;   /* adaptive filtering */
    ihdr[12] = 0u;   /* no interlace */
    if (proven_is_ok(err)) err = proven_u8str_append_grow(alloc, &s, (proven_u8str_view_t){ .ptr = k_sig, .size = 8u });
    if (proven_is_ok(err)) err = rs_png_chunk(alloc, &s, "IHDR", ihdr, sizeof(ihdr));
    if (proven_is_ok(err)) err = rs_png_chunk(alloc, &s, "IDAT", z.value.ptr, zn);
    if (proven_is_ok(err)) err = rs_png_chunk(alloc, &s, "IEND", nullptr, 0u);
    alloc.free_fn(alloc.ctx, z.value.ptr);
    if (!proven_is_ok(err)) {
        proven_u8str_destroy(alloc, &s);
        return err;
    }
    *out = s;
    return PROVEN_OK;
}
