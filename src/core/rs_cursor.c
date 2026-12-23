/* SPDX-License-Identifier: MIT */
#include "rs_cursor.h"

#include "rs_wire.h"

#include <string.h>

static void rs_cursor_image_free(proven_allocator_t alloc, rs_cursor_image_t *img) {
    if (img == nullptr) return;
    if (img->bgra != nullptr && proven_alloc_is_valid(alloc)) {
        alloc.free_fn(alloc.ctx, img->bgra);
    }
    memset(img, 0, sizeof(*img));
}

static proven_err_t rs_cursor_image_copy(
    proven_allocator_t alloc,
    rs_cursor_image_t *dst,
    const rs_cursor_image_t *src) {
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    uint8_t *buf = nullptr;
    if (src->bgra_size > 0u) {
        proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, src->bgra_size, 16u);
        if (!proven_is_ok(m.err)) return m.err;
        buf = m.value.ptr;
        memcpy(buf, src->bgra, src->bgra_size);
    }
    rs_cursor_image_free(alloc, dst);
    *dst = *src;
    dst->bgra = buf;
    return PROVEN_OK;
}

static void rs_cursor_cache_clear(rs_cursor_state_t *st) {
    if (st == nullptr) return;
    for (uint32_t i = 0; i < RS_CURSOR_CACHE_SLOTS; ++i) {
        rs_cursor_image_free(st->alloc, &st->cache[i]);
    }
    st->cache_bytes = 0u;
    st->cache_clock = 0u;
}

static void rs_cursor_cache_remove(rs_cursor_state_t *st, uint64_t unique) {
    for (uint32_t i = 0; i < RS_CURSOR_CACHE_SLOTS; ++i) {
        if (st->cache[i].bgra != nullptr && st->cache[i].unique == unique) {
            st->cache_bytes -= st->cache[i].bgra_size;
            rs_cursor_image_free(st->alloc, &st->cache[i]);
        }
    }
}

static const rs_cursor_image_t *rs_cursor_cache_find(rs_cursor_state_t *st, uint64_t unique) {
    for (uint32_t i = 0; i < RS_CURSOR_CACHE_SLOTS; ++i) {
        if (st->cache[i].bgra != nullptr && st->cache[i].unique == unique) {
            st->cache[i].last_use = ++st->cache_clock;
            return &st->cache[i];
        }
    }
    return nullptr;
}

static void rs_cursor_cache_insert(rs_cursor_state_t *st, const rs_cursor_image_t *img) {
    if (img->bgra == nullptr || img->bgra_size == 0u || img->bgra_size > RS_CURSOR_CACHE_MAX_BYTES) {
        return;
    }
    rs_cursor_cache_remove(st, img->unique);

    /* A free slot, dropping the least recently used image while there is none or the bytes run out. */
    rs_cursor_image_t *slot = nullptr;
    for (;;) {
        rs_cursor_image_t *oldest = nullptr;
        slot = nullptr;
        for (uint32_t i = 0; i < RS_CURSOR_CACHE_SLOTS; ++i) {
            rs_cursor_image_t *e = &st->cache[i];
            if (e->bgra == nullptr) {
                if (slot == nullptr) slot = e;
            } else if (oldest == nullptr || e->last_use < oldest->last_use) {
                oldest = e;
            }
        }
        if (slot != nullptr && st->cache_bytes + img->bgra_size <= RS_CURSOR_CACHE_MAX_BYTES) break;
        if (oldest == nullptr) return;
        st->cache_bytes -= oldest->bgra_size;
        rs_cursor_image_free(st->alloc, oldest);
    }

    if (proven_is_ok(rs_cursor_image_copy(st->alloc, slot, img))) {
        slot->last_use = ++st->cache_clock;
        st->cache_bytes += img->bgra_size;
    }
}

static proven_err_t rs_cursor_decode_mono(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t bpl = ((size_t)w + 7u) / 8u;
    size_t plane_bytes = bpl * (size_t)h;
    if (data_len < 2u * plane_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *and_plane = data;
    const uint8_t *xor_plane = data + plane_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *and_row = and_plane + (size_t)y * bpl;
        const uint8_t *xor_row = xor_plane + (size_t)y * bpl;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool and_bit = (and_row[x >> 3] & bit_mask) != 0u;
            bool xor_bit = (xor_row[x >> 3] & bit_mask) != 0u;
            uint32_t px = 0u;
            if (!and_bit && !xor_bit) {
                px = 0xff000000u; /* opaque black */
            } else if (!and_bit && xor_bit) {
                px = 0xffffffffu; /* opaque white */
            } else if (and_bit && !xor_bit) {
                px = 0x00000000u; /* transparent */
            } else {
                px = 0xff000000u; /* invert fallback: opaque dark */
            }
            rs_put_u32_le(out_bgra + ((size_t)y * (size_t)w + (size_t)x) * 4u, px);
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_decode_color4(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t px_bpl = ((size_t)w + 1u) / 2u;
    size_t px_bytes = px_bpl * (size_t)h;
    size_t pal_bytes = 16u * 4u;
    size_t mask_bpl = ((size_t)w + 7u) / 8u;
    size_t mask_bytes = mask_bpl * (size_t)h;
    if (data_len < px_bytes + pal_bytes + mask_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *pal = data + px_bytes;
    const uint8_t *mask_plane = pal + pal_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *src_row = data + (size_t)y * px_bpl;
        const uint8_t *mask_row = mask_plane + (size_t)y * mask_bpl;
        uint8_t *dst_row = out_bgra + (size_t)y * (size_t)w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool transparent = (mask_row[x >> 3] & bit_mask) != 0u;
            uint8_t *d = dst_row + (size_t)x * 4u;
            if (transparent) {
                d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
            } else {
                uint8_t byte = src_row[x >> 1];
                uint8_t idx = ((x & 1u) == 0u) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0fu);
                const uint8_t *pe = pal + (size_t)idx * 4u;
                d[0] = pe[0];
                d[1] = pe[1];
                d[2] = pe[2];
                d[3] = 0xffu;
            }
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_decode_color8(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t px_bytes = (size_t)w * (size_t)h;
    size_t pal_bytes = 256u * 4u;
    size_t mask_bpl = ((size_t)w + 7u) / 8u;
    size_t mask_bytes = mask_bpl * (size_t)h;
    if (data_len < px_bytes + pal_bytes + mask_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *pal = data + px_bytes;
    const uint8_t *mask_plane = pal + pal_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *src_row = data + (size_t)y * (size_t)w;
        const uint8_t *mask_row = mask_plane + (size_t)y * mask_bpl;
        uint8_t *dst_row = out_bgra + (size_t)y * (size_t)w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool transparent = (mask_row[x >> 3] & bit_mask) != 0u;
            uint8_t *d = dst_row + (size_t)x * 4u;
            if (transparent) {
                d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
            } else {
                const uint8_t *pe = pal + (size_t)src_row[x] * 4u;
                d[0] = pe[0];
                d[1] = pe[1];
                d[2] = pe[2];
                d[3] = 0xffu;
            }
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_decode_color16(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t px_bytes = (size_t)w * (size_t)h * 2u;
    size_t mask_bpl = ((size_t)w + 7u) / 8u;
    size_t mask_bytes = mask_bpl * (size_t)h;
    if (data_len < px_bytes + mask_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *mask_plane = data + px_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *src_row = data + (size_t)y * (size_t)w * 2u;
        const uint8_t *mask_row = mask_plane + (size_t)y * mask_bpl;
        uint8_t *dst_row = out_bgra + (size_t)y * (size_t)w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool transparent = (mask_row[x >> 3] & bit_mask) != 0u;
            uint8_t *d = dst_row + (size_t)x * 4u;
            if (transparent) {
                d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
            } else {
                uint16_t v = rs_get_u16_le(src_row + (size_t)x * 2u);
                uint8_t b5 = (uint8_t)(v & 0x1fu);
                uint8_t g5 = (uint8_t)((v >> 5) & 0x1fu);
                uint8_t r5 = (uint8_t)((v >> 10) & 0x1fu);
                d[0] = (uint8_t)((b5 << 3) | (b5 >> 2));
                d[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
                d[2] = (uint8_t)((r5 << 3) | (r5 >> 2));
                d[3] = 0xffu;
            }
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_decode_color24(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t px_bytes = (size_t)w * (size_t)h * 3u;
    size_t mask_bpl = ((size_t)w + 7u) / 8u;
    size_t mask_bytes = mask_bpl * (size_t)h;
    if (data_len < px_bytes + mask_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *mask_plane = data + px_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *src_row = data + (size_t)y * (size_t)w * 3u;
        const uint8_t *mask_row = mask_plane + (size_t)y * mask_bpl;
        uint8_t *dst_row = out_bgra + (size_t)y * (size_t)w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool transparent = (mask_row[x >> 3] & bit_mask) != 0u;
            const uint8_t *s = src_row + (size_t)x * 3u;
            uint8_t *d = dst_row + (size_t)x * 4u;
            if (transparent) {
                d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
            } else {
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = 0xffu;
            }
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_decode_color32(
    uint16_t w,
    uint16_t h,
    const uint8_t *data,
    size_t data_len,
    uint8_t *out_bgra) {
    size_t px_bytes = (size_t)w * (size_t)h * 4u;
    size_t mask_bpl = ((size_t)w + 7u) / 8u;
    if (data_len < px_bytes + mask_bpl * (size_t)h) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *mask_plane = data + px_bytes;
    for (uint16_t y = 0; y < h; ++y) {
        const uint8_t *src_row = data + (size_t)y * (size_t)w * 4u;
        const uint8_t *mask_row = mask_plane + (size_t)y * mask_bpl;
        uint8_t *dst_row = out_bgra + (size_t)y * (size_t)w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            uint8_t bit_mask = (uint8_t)(0x80u >> (x & 7u));
            bool transparent = (mask_row[x >> 3] & bit_mask) != 0u;
            const uint8_t *s = src_row + (size_t)x * 4u;
            uint8_t *d = dst_row + (size_t)x * 4u;
            if (transparent) {
                d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
            } else {
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = 0xffu;
            }
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_cursor_apply_spice_cursor(
    rs_cursor_state_t *st,
    const uint8_t *p,
    size_t rem) {
    if (rem < 2u) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t flags = rs_get_u16_le(p + 0);
    if ((flags & RS_SPICE_CURSOR_FLAG_NONE) != 0u) {
        rs_cursor_image_free(st->alloc, &st->current);
        st->has_image = false;
        ++st->generation;
        return PROVEN_OK;
    }

    if (rem < 19u) return PROVEN_ERR_INVALID_FORMAT;
    uint64_t unique = rs_get_u64_le(p + 2);
    uint8_t ctype = p[10];
    uint16_t w = rs_get_u16_le(p + 11);
    uint16_t h = rs_get_u16_le(p + 13);
    uint16_t hot_x = rs_get_u16_le(p + 15);
    uint16_t hot_y = rs_get_u16_le(p + 17);

    if ((flags & RS_SPICE_CURSOR_FLAG_FROM_CACHE) != 0u) {
        const rs_cursor_image_t *cached = rs_cursor_cache_find(st, unique);
        if (cached == nullptr) return PROVEN_ERR_NOT_FOUND;
        proven_err_t err = rs_cursor_image_copy(st->alloc, &st->current, cached);
        if (!proven_is_ok(err)) return err;
        st->has_image = true;
        ++st->generation;
        return PROVEN_OK;
    }

    if (w == 0u || h == 0u || w > RS_CURSOR_MAX_DIM || h > RS_CURSOR_MAX_DIM) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (hot_x >= w) hot_x = (uint16_t)(w - 1u);
    if (hot_y >= h) hot_y = (uint16_t)(h - 1u);
    if (!proven_alloc_is_valid(st->alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t out_bytes = (size_t)w * (size_t)h * 4u;
    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, out_bytes, 16u);
    if (!proven_is_ok(mem.err)) return mem.err;

    const uint8_t *data = p + 19u;
    size_t data_len = rem - 19u;
    proven_err_t dec_err = PROVEN_ERR_UNSUPPORTED;

    switch (ctype) {
    case RS_SPICE_CURSOR_TYPE_ALPHA:
        if (data_len < out_bytes) {
            dec_err = PROVEN_ERR_INVALID_FORMAT;
        } else {
            memcpy(mem.value.ptr, data, out_bytes);
            dec_err = PROVEN_OK;
        }
        break;
    case RS_SPICE_CURSOR_TYPE_MONO:
        dec_err = rs_cursor_decode_mono(w, h, data, data_len, mem.value.ptr);
        break;
    case RS_SPICE_CURSOR_TYPE_COLOR4:
        dec_err = rs_cursor_decode_color4(w, h, data, data_len, mem.value.ptr);
        break;
    case RS_SPICE_CURSOR_TYPE_COLOR8:
        dec_err = rs_cursor_decode_color8(w, h, data, data_len, mem.value.ptr);
        break;
    case RS_SPICE_CURSOR_TYPE_COLOR16:
        dec_err = rs_cursor_decode_color16(w, h, data, data_len, mem.value.ptr);
        break;
    case RS_SPICE_CURSOR_TYPE_COLOR24:
        dec_err = rs_cursor_decode_color24(w, h, data, data_len, mem.value.ptr);
        break;
    case RS_SPICE_CURSOR_TYPE_COLOR32:
        dec_err = rs_cursor_decode_color32(w, h, data, data_len, mem.value.ptr);
        break;
    default:
        dec_err = PROVEN_ERR_UNSUPPORTED;
        break;
    }

    if (!proven_is_ok(dec_err)) {
        st->alloc.free_fn(st->alloc.ctx, mem.value.ptr);
        return dec_err;
    }

    rs_cursor_image_free(st->alloc, &st->current);
    st->current.unique = unique;
    st->current.width = w;
    st->current.height = h;
    st->current.hot_x = hot_x;
    st->current.hot_y = hot_y;
    st->current.bgra = mem.value.ptr;
    st->current.bgra_size = out_bytes;
    st->has_image = true;
    ++st->generation;

    if ((flags & RS_SPICE_CURSOR_FLAG_CACHE_ME) != 0u) {
        rs_cursor_cache_insert(st, &st->current);
    }
    return PROVEN_OK;
}

void rs_cursor_init(rs_cursor_state_t *st, proven_allocator_t alloc) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
    st->alloc = alloc;
}

void rs_cursor_destroy(rs_cursor_state_t *st) {
    if (st == nullptr) return;
    rs_cursor_image_free(st->alloc, &st->current);
    rs_cursor_cache_clear(st);
    st->visible = false;
    st->has_image = false;
}

void rs_cursor_reset(rs_cursor_state_t *st) {
    if (st == nullptr) return;
    rs_cursor_image_free(st->alloc, &st->current);
    rs_cursor_cache_clear(st);
    st->visible = false;
    st->x = 0;
    st->y = 0;
    st->trail_length = 0u;
    st->trail_frequency = 0u;
    st->has_image = false;
    ++st->generation;
}

proven_err_t rs_cursor_handle_msg(
    rs_cursor_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body) {
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;
    const uint8_t *p = body.ptr;
    size_t sz = body.size;

    switch (msg_type) {
    case RS_SPICE_MSG_CURSOR_INIT: {
        if (p == nullptr || sz < 11u) return PROVEN_ERR_INVALID_FORMAT;
        int16_t nx = (int16_t)rs_get_u16_le(p + 0);
        int16_t ny = (int16_t)rs_get_u16_le(p + 2);
        uint16_t ntl = rs_get_u16_le(p + 4);
        uint16_t ntf = rs_get_u16_le(p + 6);
        bool nvis = p[8] != 0u;
        rs_cursor_cache_clear(st);   /* the server starts an empty cache here too */
        proven_err_t err = rs_cursor_apply_spice_cursor(st, p + 9u, sz - 9u);
        if (proven_is_ok(err)) {
            st->x = nx;
            st->y = ny;
            st->trail_length = ntl;
            st->trail_frequency = ntf;
            st->visible = nvis;
        }
        return err;
    }

    case RS_SPICE_MSG_CURSOR_RESET:
        rs_cursor_reset(st);
        return PROVEN_OK;

    case RS_SPICE_MSG_CURSOR_SET: {
        if (p == nullptr || sz < 7u) return PROVEN_ERR_INVALID_FORMAT;
        int16_t nx = (int16_t)rs_get_u16_le(p + 0);
        int16_t ny = (int16_t)rs_get_u16_le(p + 2);
        bool nvis = p[4] != 0u;
        proven_err_t err = rs_cursor_apply_spice_cursor(st, p + 5u, sz - 5u);
        if (proven_is_ok(err)) {
            st->x = nx;
            st->y = ny;
            st->visible = nvis;
        }
        return err;
    }

    case RS_SPICE_MSG_CURSOR_MOVE: {
        if (p == nullptr || sz < 4u) return PROVEN_ERR_INVALID_FORMAT;
        bool was_vis = st->visible;
        st->x = (int16_t)rs_get_u16_le(p + 0);
        st->y = (int16_t)rs_get_u16_le(p + 2);
        st->visible = true;
        if (!was_vis) ++st->generation;
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_CURSOR_HIDE:
        st->visible = false;
        ++st->generation;
        return PROVEN_OK;

    case RS_SPICE_MSG_CURSOR_TRAIL:
        if (p == nullptr || sz < 4u) return PROVEN_ERR_INVALID_FORMAT;
        st->trail_length = rs_get_u16_le(p + 0);
        st->trail_frequency = rs_get_u16_le(p + 2);
        return PROVEN_OK;

    case RS_SPICE_MSG_CURSOR_INVAL_ONE:
        if (p == nullptr || sz < 8u) return PROVEN_ERR_INVALID_FORMAT;
        rs_cursor_cache_remove(st, rs_get_u64_le(p + 0));
        return PROVEN_OK;

    case RS_SPICE_MSG_CURSOR_INVAL_ALL:
        rs_cursor_cache_clear(st);
        return PROVEN_OK;

    default:
        return PROVEN_OK;
    }
}
