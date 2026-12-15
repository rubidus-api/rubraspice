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

void rs_palette_cache_init(rs_palette_cache_t *c) {
    if (c == nullptr) return;
    memset(c, 0, sizeof(*c));
}

void rs_palette_cache_clear(proven_allocator_t alloc, rs_palette_cache_t *c) {
    if (c == nullptr) return;
    if (c->entries != nullptr && proven_alloc_is_valid(alloc)) {
        alloc.free_fn(alloc.ctx, c->entries);
    }
    memset(c, 0, sizeof(*c));
}

void rs_palette_cache_remove(rs_palette_cache_t *c, uint64_t id) {
    if (c == nullptr || c->entries == nullptr) return;
    for (uint32_t i = 0u; i < c->cap; ++i) {
        if (c->entries[i].used && c->entries[i].id == id) {
            memset(&c->entries[i], 0, sizeof(c->entries[i]));
            return;
        }
    }
}

const rs_palette_entry_t *rs_palette_cache_find(rs_palette_cache_t *c, uint64_t id) {
    if (c == nullptr || c->entries == nullptr) return nullptr;
    for (uint32_t i = 0u; i < c->cap; ++i) {
        if (c->entries[i].used && c->entries[i].id == id) {
            c->entries[i].seq = ++c->next_seq;
            return &c->entries[i];
        }
    }
    return nullptr;
}

void rs_palette_cache_put(
    proven_allocator_t alloc,
    rs_palette_cache_t *c,
    uint64_t id,
    const uint32_t *ents,
    uint16_t num_ents) {
    if (c == nullptr || ents == nullptr || num_ents > 256u || !proven_alloc_is_valid(alloc)) {
        return;
    }
    if (c->entries == nullptr) {
        size_t bytes = (size_t)RS_PALETTE_CACHE_SLOTS * sizeof(rs_palette_entry_t);
        proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, bytes, 16u);
        if (!proven_is_ok(mem.err)) return;
        memset(mem.value.ptr, 0, bytes);
        c->entries = (rs_palette_entry_t *)mem.value.ptr;
        c->cap = RS_PALETTE_CACHE_SLOTS;
    }

    uint32_t slot = c->cap;
    uint32_t lru_slot = 0u;
    uint64_t lru_seq = UINT64_MAX;
    for (uint32_t i = 0u; i < c->cap; ++i) {
        if (c->entries[i].used && c->entries[i].id == id) {
            slot = i;
            break;
        }
        if (!c->entries[i].used && slot == c->cap) {
            slot = i;
        }
        if (c->entries[i].used && c->entries[i].seq < lru_seq) {
            lru_seq = c->entries[i].seq;
            lru_slot = i;
        }
    }
    if (slot == c->cap) {
        slot = lru_slot;
    }
    c->entries[slot].used = true;
    c->entries[slot].id = id;
    c->entries[slot].seq = ++c->next_seq;
    c->entries[slot].num_ents = num_ents;
    if (num_ents > 0u) {
        memcpy(c->entries[slot].ents, ents, (size_t)num_ents * sizeof(uint32_t));
    }
}

proven_err_t rs_decode_bitmap_ex(
    proven_allocator_t alloc,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_palette_cache_t *pal_cache,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha) {
    if (out_has_alpha != nullptr) *out_has_alpha = false;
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
        if (pal_cache == nullptr) return PROVEN_ERR_UNSUPPORTED;
        if (msg.size - pos < 8u) return PROVEN_ERR_INVALID_FORMAT;
        uint64_t pal_id = rs_get_u64_le(msg.ptr + pos);
        pos += 8u;
        const rs_palette_entry_t *pe = rs_palette_cache_find(pal_cache, pal_id);
        if (pe == nullptr) return PROVEN_ERR_NOT_FOUND;
        num_pal = pe->num_ents;
        if (num_pal > 0u) {
            memcpy(palette_ents, pe->ents, (size_t)num_pal * sizeof(uint32_t));
        }
    } else {
        if (msg.size - pos < 4u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t pal_off = rs_get_u32_le(msg.ptr + pos);
        pos += 4u;
        if (pal_off != 0u) {
            if ((size_t)pal_off > msg.size || msg.size - (size_t)pal_off < 10u) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            const uint8_t *pp = msg.ptr + pal_off;
            uint64_t pal_unique = rs_get_u64_le(pp + 0);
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
            if ((flags & RS_SPICE_BITMAP_FLAG_PAL_CACHE_ME) != 0u && pal_cache != nullptr) {
                rs_palette_cache_put(alloc, pal_cache, pal_unique, palette_ents, num_pal);
            }
        }
    }

    /* SpiceBitmap pixel data is marshalled inline immediately after pal (no data_off field) */
    size_t src_off = pos;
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

    if (out_has_alpha != nullptr) {
        *out_has_alpha = (fmt == RS_SPICE_BITMAP_FMT_RGBA || fmt == RS_SPICE_BITMAP_FMT_8BIT_A);
    }
    return PROVEN_OK;
}

proven_err_t rs_decode_bitmap(
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    return rs_decode_bitmap_ex(
        (proven_allocator_t){ 0 }, msg, payload_off, expected_w, expected_h,
        nullptr, out_bgra, out_size, nullptr);
}
