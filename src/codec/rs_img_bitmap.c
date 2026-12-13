/* SPDX-License-Identifier: MIT */
#include "rs_img_decoders.h"

#include "rs_core.h"
#include "rs_spice_proto.h"
#include "rs_wire.h"

#include <string.h>

static uint32_t rs_expand_5to8(uint32_t v) {
    v &= 0x1fu;
    return (v << 3) | (v >> 2);
}

proven_err_t rs_decode_bitmap(
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    if (msg.ptr == nullptr || out_bgra == nullptr || expected_w == 0 || expected_h == 0) {
        return PROVEN_ERR_INVALID_ARG;
    }

    if (expected_w > (uint32_t)(INT32_MAX / 4)) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t out_spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0;
    proven_err_t err = rs_surface_validate(&out_spec, out_size, &needed_out);
    if (!proven_is_ok(err)) {
        return err;
    }

    /* SpiceBitmap fixed header: format(1), flags(1), x(4), y(4), stride(4) = 14 bytes */
    size_t pos = payload_off;
    if (pos > msg.size || msg.size - pos < 14u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    const uint8_t *p = msg.ptr + pos;
    uint8_t fmt = p[0];
    uint8_t flags = p[1];
    uint32_t bw = rs_get_u32_le(p + 2);
    uint32_t bh = rs_get_u32_le(p + 6);
    uint32_t stride = rs_get_u32_le(p + 10);
    pos += 14u;

    if (bw != expected_w || bh != expected_h || stride == 0) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint32_t palette_ents[256] = { 0 };
    uint16_t num_pal = 0;
    if ((flags & RS_SPICE_BITMAP_FLAG_PAL_FROM_CACHE) != 0u) {
        if (msg.size - pos < 8u) return PROVEN_ERR_INVALID_FORMAT;
        pos += 8u; /* palette_id */
    } else {
        if (msg.size - pos < 4u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t pal_off = rs_get_u32_le(msg.ptr + pos);
        pos += 4u;
        if (pal_off != 0u) {
            if ((size_t)pal_off > msg.size || msg.size - (size_t)pal_off < 10u) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            const uint8_t *pp = msg.ptr + pal_off;
            num_pal = rs_get_u16_le(pp + 8);
            if (num_pal > 256u) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            size_t pal_bytes = (size_t)num_pal * 4u;
            if (msg.size - ((size_t)pal_off + 10u) < pal_bytes) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            for (uint16_t i = 0; i < num_pal; ++i) {
                palette_ents[i] = rs_get_u32_le(pp + 10u + (size_t)i * 4u);
            }
        }
    }

    if (msg.size - pos < 4u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t data_off = rs_get_u32_le(msg.ptr + pos);
    pos += 4u;

    /* Some SPICE marshallers emit data_off as offset into msg, or 0 when inline after header */
    size_t src_off = (data_off != 0u) ? (size_t)data_off : pos;
    size_t src_bytes = 0;
    if (PROVEN_CKD_MUL(&src_bytes, (size_t)stride, (size_t)bh)) {
        return PROVEN_ERR_OVERFLOW;
    }
    if (src_off > msg.size || msg.size - src_off < src_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    /* Minimum bytes per row check per format */
    size_t min_row = 0;
    switch (fmt) {
    case RS_SPICE_BITMAP_FMT_32BIT:
    case RS_SPICE_BITMAP_FMT_RGBA:
        if (PROVEN_CKD_MUL(&min_row, (size_t)bw, 4u)) return PROVEN_ERR_OVERFLOW;
        break;
    case RS_SPICE_BITMAP_FMT_24BIT:
        if (PROVEN_CKD_MUL(&min_row, (size_t)bw, 3u)) return PROVEN_ERR_OVERFLOW;
        break;
    case RS_SPICE_BITMAP_FMT_16BIT:
        if (PROVEN_CKD_MUL(&min_row, (size_t)bw, 2u)) return PROVEN_ERR_OVERFLOW;
        break;
    case RS_SPICE_BITMAP_FMT_8BIT:
    case RS_SPICE_BITMAP_FMT_8BIT_A:
        min_row = (size_t)bw;
        break;
    case RS_SPICE_BITMAP_FMT_4BIT_LE:
    case RS_SPICE_BITMAP_FMT_4BIT_BE:
        min_row = ((size_t)bw + 1u) / 2u;
        break;
    case RS_SPICE_BITMAP_FMT_1BIT_LE:
    case RS_SPICE_BITMAP_FMT_1BIT_BE:
        min_row = ((size_t)bw + 7u) / 8u;
        break;
    default:
        return PROVEN_ERR_UNSUPPORTED;
    }
    if ((size_t)stride < min_row) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *src_base = msg.ptr + src_off;
    bool top_down = (flags & RS_SPICE_BITMAP_FLAG_TOP_DOWN) != 0u;
    size_t dst_stride = (size_t)bw * 4u;

    for (uint32_t y = 0; y < bh; ++y) {
        uint32_t dst_y = top_down ? y : (bh - 1u - y);
        const uint8_t *srow = src_base + (size_t)y * (size_t)stride;
        uint8_t *drow = out_bgra + (size_t)dst_y * dst_stride;

        switch (fmt) {
        case RS_SPICE_BITMAP_FMT_32BIT:
        case RS_SPICE_BITMAP_FMT_RGBA:
            memcpy(drow, srow, dst_stride);
            if (fmt == RS_SPICE_BITMAP_FMT_32BIT) {
                for (uint32_t x = 0; x < bw; ++x) {
                    drow[(size_t)x * 4u + 3u] = 0xffu;
                }
            }
            break;
        case RS_SPICE_BITMAP_FMT_24BIT:
            for (uint32_t x = 0; x < bw; ++x) {
                drow[(size_t)x * 4u + 0u] = srow[(size_t)x * 3u + 0u];
                drow[(size_t)x * 4u + 1u] = srow[(size_t)x * 3u + 1u];
                drow[(size_t)x * 4u + 2u] = srow[(size_t)x * 3u + 2u];
                drow[(size_t)x * 4u + 3u] = 0xffu;
            }
            break;
        case RS_SPICE_BITMAP_FMT_16BIT:
            for (uint32_t x = 0; x < bw; ++x) {
                uint16_t px = rs_get_u16_le(srow + (size_t)x * 2u);
                drow[(size_t)x * 4u + 0u] = (uint8_t)rs_expand_5to8(px);
                drow[(size_t)x * 4u + 1u] = (uint8_t)rs_expand_5to8(px >> 5);
                drow[(size_t)x * 4u + 2u] = (uint8_t)rs_expand_5to8(px >> 10);
                drow[(size_t)x * 4u + 3u] = 0xffu;
            }
            break;
        case RS_SPICE_BITMAP_FMT_8BIT:
            for (uint32_t x = 0; x < bw; ++x) {
                uint8_t idx = srow[x];
                uint32_t c = (idx < num_pal) ? palette_ents[idx] : 0u;
                rs_put_u32_le(drow + (size_t)x * 4u, c | 0xff000000u);
            }
            break;
        case RS_SPICE_BITMAP_FMT_8BIT_A:
            for (uint32_t x = 0; x < bw; ++x) {
                uint8_t a = srow[x];
                drow[(size_t)x * 4u + 0u] = a;
                drow[(size_t)x * 4u + 1u] = a;
                drow[(size_t)x * 4u + 2u] = a;
                drow[(size_t)x * 4u + 3u] = a;
            }
            break;
        case RS_SPICE_BITMAP_FMT_4BIT_LE:
        case RS_SPICE_BITMAP_FMT_4BIT_BE:
            for (uint32_t x = 0; x < bw; ++x) {
                uint8_t b = srow[x >> 1];
                uint8_t idx = (fmt == RS_SPICE_BITMAP_FMT_4BIT_BE)
                    ? ((x & 1u) == 0u ? (b >> 4) : (b & 0x0fu))
                    : ((x & 1u) == 0u ? (b & 0x0fu) : (b >> 4));
                uint32_t c = (idx < num_pal) ? palette_ents[idx] : 0u;
                rs_put_u32_le(drow + (size_t)x * 4u, c | 0xff000000u);
            }
            break;
        case RS_SPICE_BITMAP_FMT_1BIT_LE:
        case RS_SPICE_BITMAP_FMT_1BIT_BE:
            for (uint32_t x = 0; x < bw; ++x) {
                uint8_t b = srow[x >> 3];
                uint8_t bit = (fmt == RS_SPICE_BITMAP_FMT_1BIT_BE)
                    ? ((b >> (7u - (x & 7u))) & 1u)
                    : ((b >> (x & 7u)) & 1u);
                uint32_t c = (bit < num_pal) ? palette_ents[bit] : (bit ? 0xffffffffu : 0xff000000u);
                rs_put_u32_le(drow + (size_t)x * 4u, c | 0xff000000u);
            }
            break;
        default:
            return PROVEN_ERR_UNSUPPORTED;
        }
    }

    return PROVEN_OK;
}
