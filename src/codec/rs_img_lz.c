/* SPDX-License-Identifier: MIT */
#include "rs_img_decoders.h"

#include "proven_codec.h"
#include "rs_core.h"
#include "rs_spice_proto.h"
#include "rs_wire.h"

#include <string.h>

#define RS_LZ_MAGIC_LE 0x4c5a2020u /* encode_32(*(uint32_t *)"LZ  ") -> bytes "  ZL" on wire */

enum {
    RS_LZ_TYPE_INVALID = 0,
    RS_LZ_TYPE_PLT1_LE = 1,
    RS_LZ_TYPE_PLT1_BE = 2,
    RS_LZ_TYPE_PLT4_LE = 3,
    RS_LZ_TYPE_PLT4_BE = 4,
    RS_LZ_TYPE_PLT8 = 5,
    RS_LZ_TYPE_RGB16 = 6,
    RS_LZ_TYPE_RGB24 = 7,
    RS_LZ_TYPE_RGB32 = 8,
    RS_LZ_TYPE_RGBA = 9,
    RS_LZ_TYPE_XXXA = 10,
    RS_LZ_TYPE_A8 = 11,
};

static_assert((RS_GLZ_HIST_INIT_SLOTS & (RS_GLZ_HIST_INIT_SLOTS - 1u)) == 0u,
              "RS_GLZ_HIST_INIT_SLOTS must be a power of two");
static_assert((RS_GLZ_HIST_MAX_SLOTS & (RS_GLZ_HIST_MAX_SLOTS - 1u)) == 0u,
              "RS_GLZ_HIST_MAX_SLOTS must be a power of two");
static_assert(RS_GLZ_HIST_INIT_SLOTS <= RS_GLZ_HIST_MAX_SLOTS,
              "RS_GLZ_HIST_INIT_SLOTS must not exceed RS_GLZ_HIST_MAX_SLOTS");

#define RS_GLZ_HIST_TABLE_MAX (RS_GLZ_HIST_MAX_SLOTS * 2u) /* load factor <= 0.5 at max entries */

void rs_glz_dict_init(rs_glz_dict_t *dict, size_t max_bytes) {
    if (dict == nullptr) return;
    memset(dict, 0, sizeof(*dict));
    dict->max_bytes = max_bytes > 0 ? max_bytes : RS_GLZ_DICT_DEFAULT_MAX_BYTES;
}

void rs_glz_dict_reset(proven_allocator_t alloc, rs_glz_dict_t *dict) {
    if (dict == nullptr) return;
    if (dict->entries != nullptr && proven_alloc_is_valid(alloc)) {
        for (uint32_t i = 0; i < dict->cap; ++i) {
            if (dict->entries[i].bgra != nullptr) {
                alloc.free_fn(alloc.ctx, dict->entries[i].bgra);
            }
        }
        alloc.free_fn(alloc.ctx, dict->entries);
    }
    size_t max_b = dict->max_bytes;
    memset(dict, 0, sizeof(*dict));
    dict->max_bytes = max_b;
}

const rs_glz_entry_t *rs_glz_dict_find(const rs_glz_dict_t *dict, uint64_t id) {
    if (dict == nullptr || dict->entries == nullptr || dict->cap == 0u) return nullptr;
    uint32_t mask = dict->cap - 1u;
    uint32_t slot = (uint32_t)id & mask;
    for (uint32_t step = 0u; step < dict->cap; ++step) {
        const rs_glz_entry_t *ent = &dict->entries[slot];
        if (ent->bgra == nullptr) return nullptr;
        if (ent->id == id) return ent;
        slot = (slot + 1u) & mask;
    }
    return nullptr;
}

static void rs_flip_bgra_top_down(uint8_t *out_bgra, uint32_t w, uint32_t h) {
    if (h <= 1u) return;
    size_t row_bytes = (size_t)w * 4u;
    for (uint32_t y = 0; y < h / 2u; ++y) {
        uint8_t *top_row = out_bgra + (size_t)y * row_bytes;
        uint8_t *bot_row = out_bgra + (size_t)(h - 1u - y) * row_bytes;
        for (size_t x = 0; x < row_bytes; ++x) {
            uint8_t tmp = top_row[x];
            top_row[x] = bot_row[x];
            bot_row[x] = tmp;
        }
    }
}

static void rs_glz_dict_erase_slot(
    proven_allocator_t alloc,
    rs_glz_dict_t *dict,
    uint32_t slot) {
    dict->total_bytes -= dict->entries[slot].size;
    alloc.free_fn(alloc.ctx, dict->entries[slot].bgra);
    --dict->count;

    uint32_t mask = dict->cap - 1u;
    uint32_t hole = slot;
    uint32_t cur = (hole + 1u) & mask;
    while (dict->entries[cur].bgra != nullptr) {
        uint32_t home = (uint32_t)dict->entries[cur].id & mask;
        if (((cur - home) & mask) >= ((cur - hole) & mask)) {
            dict->entries[hole] = dict->entries[cur];
            hole = cur;
        }
        cur = (cur + 1u) & mask;
    }
    memset(&dict->entries[hole], 0, sizeof(dict->entries[hole]));
}

static void rs_glz_dict_evict_window(
    proven_allocator_t alloc,
    rs_glz_dict_t *dict,
    uint64_t min_keep_id) {
    if (dict == nullptr || dict->entries == nullptr || !proven_alloc_is_valid(alloc)) return;
    for (uint32_t i = 0u; i < dict->cap; ) {
        if (dict->entries[i].bgra != nullptr && dict->entries[i].id < min_keep_id) {
            rs_glz_dict_erase_slot(alloc, dict, i);
        } else {
            ++i;
        }
    }
}

static bool rs_glz_dict_ensure_cap(
    proven_allocator_t alloc,
    rs_glz_dict_t *dict,
    uint32_t min_cap) {
    if (dict->cap >= min_cap && dict->entries != nullptr) return true;
    uint32_t new_cap = (dict->cap == 0u) ? RS_GLZ_HIST_INIT_SLOTS : (dict->cap * 2u);
    while (new_cap < min_cap && new_cap < RS_GLZ_HIST_TABLE_MAX) {
        new_cap *= 2u;
    }
    if (new_cap > RS_GLZ_HIST_TABLE_MAX) new_cap = RS_GLZ_HIST_TABLE_MAX;
    if (new_cap <= dict->cap) return false;

    size_t new_bytes = 0u;
    if (PROVEN_CKD_MUL(&new_bytes, (size_t)new_cap, sizeof(rs_glz_entry_t))) {
        return false;
    }
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, new_bytes, 16u);
    if (!proven_is_ok(mem.err)) return false;
    rs_glz_entry_t *arr = (rs_glz_entry_t *)mem.value.ptr;
    memset(arr, 0, new_bytes);
    if (dict->entries != nullptr) {
        uint32_t new_mask = new_cap - 1u;
        for (uint32_t i = 0u; i < dict->cap; ++i) {
            if (dict->entries[i].bgra == nullptr) continue;
            uint32_t dst = (uint32_t)dict->entries[i].id & new_mask;
            while (arr[dst].bgra != nullptr) {
                dst = (dst + 1u) & new_mask;
            }
            arr[dst] = dict->entries[i];
        }
        alloc.free_fn(alloc.ctx, dict->entries);
    }
    dict->entries = arr;
    dict->cap = new_cap;
    return true;
}

static void rs_glz_dict_insert(
    proven_allocator_t alloc,
    rs_glz_dict_t *dict,
    uint64_t id,
    const uint8_t *bgra,
    size_t size,
    uint32_t w,
    uint32_t h) {
    if (dict == nullptr || bgra == nullptr || size == 0u || size > dict->max_bytes ||
        !proven_alloc_is_valid(alloc)) {
        return;
    }

    /* Replace existing entry if same image ID already occupies a slot */
    if (dict->entries != nullptr && dict->cap > 0u) {
        uint32_t mask = dict->cap - 1u;
        uint32_t slot = (uint32_t)id & mask;
        for (uint32_t step = 0u; step < dict->cap; ++step) {
            if (dict->entries[slot].bgra == nullptr) break;
            if (dict->entries[slot].id == id) {
                rs_glz_dict_erase_slot(alloc, dict, slot);
                break;
            }
            slot = (slot + 1u) & mask;
        }
    }

    /* Evict oldest entries (smallest ID) while over byte or slot quota */
    while (dict->count > 0u &&
           (size > dict->max_bytes - dict->total_bytes || dict->count >= RS_GLZ_HIST_MAX_SLOTS)) {
        uint32_t oldest_idx = dict->cap;
        uint64_t oldest_id = UINT64_MAX;
        for (uint32_t i = 0u; i < dict->cap; ++i) {
            if (dict->entries[i].bgra != nullptr &&
                (oldest_idx == dict->cap || dict->entries[i].id < oldest_id)) {
                oldest_id = dict->entries[i].id;
                oldest_idx = i;
            }
        }
        if (oldest_idx == dict->cap) break;
        rs_glz_dict_erase_slot(alloc, dict, oldest_idx);
    }

    uint32_t need_cap = RS_GLZ_HIST_INIT_SLOTS;
    while (need_cap < (dict->count + 1u) * 2u && need_cap < RS_GLZ_HIST_TABLE_MAX) {
        need_cap *= 2u;
    }
    if (!rs_glz_dict_ensure_cap(alloc, dict, need_cap)) return;

    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, size, 16u);
    if (!proven_is_ok(mem.err)) return;
    memcpy(mem.value.ptr, bgra, size);

    uint32_t mask = dict->cap - 1u;
    uint32_t slot = (uint32_t)id & mask;
    while (dict->entries[slot].bgra != nullptr) {
        slot = (slot + 1u) & mask;
    }
    dict->entries[slot].id = id;
    dict->entries[slot].bgra = mem.value.ptr;
    dict->entries[slot].size = size;
    dict->entries[slot].width = w;
    dict->entries[slot].height = h;
    dict->total_bytes += size;
    ++dict->count;
}

static proven_err_t rs_lz_decode_rgb_stream(
    const uint8_t *src,
    size_t src_len,
    size_t *out_consumed,
    uint8_t lz_type,
    uint32_t width,
    uint32_t height,
    bool top_down,
    uint8_t *out_bgra) {
    size_t total_px = 0;
    if (PROVEN_CKD_MUL(&total_px, (size_t)width, (size_t)height)) {
        return PROVEN_ERR_OVERFLOW;
    }

    size_t pos = 0;
    size_t px_out = 0;
    size_t bpp_wire = (lz_type == RS_LZ_TYPE_RGB16) ? 2u : 3u;

    /* Decode into wire-order pixel buffer in out_bgra (4 bytes/px) */
    while (px_out < total_px) {
        if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
        uint8_t ctrl = src[pos++];
        if (ctrl < 32u) {
            size_t run = (size_t)ctrl + 1u;
            if (run > total_px - px_out) return PROVEN_ERR_INVALID_FORMAT;
            size_t need_bytes = run * bpp_wire;
            if (src_len - pos < need_bytes) return PROVEN_ERR_INVALID_FORMAT;

            for (size_t i = 0; i < run; ++i) {
                uint8_t *dst = out_bgra + (px_out + i) * 4u;
                if (lz_type == RS_LZ_TYPE_RGB16) {
                    uint16_t v = rs_get_u16_be(src + pos);
                    pos += 2u;
                    uint32_t b = (v & 0x1fu);
                    uint32_t g = ((v >> 5) & 0x1fu);
                    uint32_t r = ((v >> 10) & 0x1fu);
                    dst[0] = (uint8_t)((b << 3) | (b >> 2));
                    dst[1] = (uint8_t)((g << 3) | (g >> 2));
                    dst[2] = (uint8_t)((r << 3) | (r >> 2));
                    dst[3] = 0xffu;
                } else {
                    dst[0] = src[pos + 0u];
                    dst[1] = src[pos + 1u];
                    dst[2] = src[pos + 2u];
                    dst[3] = 0xffu;
                    pos += 3u;
                }
            }
            px_out += run;
        } else {
            size_t len = (size_t)(ctrl >> 5);
            size_t ofs = (size_t)(ctrl & 0x1fu) << 8;
            if (len == 7u) {
                uint8_t extra = 0;
                do {
                    if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                    extra = src[pos++];
                    if (PROVEN_CKD_ADD(&len, len, (size_t)extra)) {
                        return PROVEN_ERR_OVERFLOW;
                    }
                } while (extra == 255u);
            }
            if (lz_type == RS_LZ_TYPE_RGB16) {
                if (PROVEN_CKD_ADD(&len, len, 1u)) {
                    return PROVEN_ERR_OVERFLOW;
                }
            }

            if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
            uint8_t ofs_lo = src[pos++];
            ofs += (size_t)ofs_lo;

            if (ofs == ((31u << 8) | 255u)) {
                if (src_len - pos < 2u) return PROVEN_ERR_INVALID_FORMAT;
                ofs += (size_t)rs_get_u16_be(src + pos);
                pos += 2u;
            }
            ofs += 1u;

            if (ofs == 0 || ofs > px_out || len > total_px - px_out) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            for (size_t i = 0; i < len; ++i) {
                const uint8_t *ref = out_bgra + (px_out + i - ofs) * 4u;
                uint8_t *dst = out_bgra + (px_out + i) * 4u;
                dst[0] = ref[0];
                dst[1] = ref[1];
                dst[2] = ref[2];
                dst[3] = ref[3];
            }
            px_out += len;
        }
    }

    if (!top_down) {
        rs_flip_bgra_top_down(out_bgra, width, height);
    }

    if (out_consumed != nullptr) *out_consumed = pos;
    return PROVEN_OK;
}

static proven_err_t rs_glz_decode_stream(
    const uint8_t *src,
    size_t src_len,
    size_t *out_consumed,
    uint8_t lz_type,
    bool is_alpha,
    uint32_t width,
    uint32_t height,
    const rs_glz_dict_t *glz_dict,
    uint64_t glz_base_id,
    uint8_t *out_bgra) {
    size_t total_px = 0;
    if (PROVEN_CKD_MUL(&total_px, (size_t)width, (size_t)height)) {
        return PROVEN_ERR_OVERFLOW;
    }

    size_t pos = 0;
    size_t px_out = 0;
    size_t bpp_wire = is_alpha ? 1u : ((lz_type == RS_LZ_TYPE_RGB16) ? 2u : 3u);

    /* Decodes into wire scanline order; caller handles dictionary insertion and top_down flip */
    while (px_out < total_px) {
        if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
        uint8_t ctrl = src[pos++];
        if (ctrl < 32u) {
            size_t run = (size_t)ctrl + 1u;
            if (run > total_px - px_out) return PROVEN_ERR_INVALID_FORMAT;
            size_t need_bytes = run * bpp_wire;
            if (src_len - pos < need_bytes) return PROVEN_ERR_INVALID_FORMAT;

            for (size_t i = 0; i < run; ++i) {
                uint8_t *dst = out_bgra + (px_out + i) * 4u;
                if (is_alpha) {
                    dst[3] = src[pos++];
                } else if (lz_type == RS_LZ_TYPE_RGB16) {
                    uint16_t v = rs_get_u16_be(src + pos);
                    pos += 2u;
                    uint32_t b = (v & 0x1fu);
                    uint32_t g = ((v >> 5) & 0x1fu);
                    uint32_t r = ((v >> 10) & 0x1fu);
                    dst[0] = (uint8_t)((b << 3) | (b >> 2));
                    dst[1] = (uint8_t)((g << 3) | (g >> 2));
                    dst[2] = (uint8_t)((r << 3) | (r >> 2));
                    dst[3] = 0xffu;
                } else {
                    dst[0] = src[pos + 0u];
                    dst[1] = src[pos + 1u];
                    dst[2] = src[pos + 2u];
                    dst[3] = 0xffu;
                    pos += 3u;
                }
            }
            px_out += run;
        } else {
            size_t len = (size_t)(ctrl >> 5);
            uint8_t pixel_flag = (ctrl >> 4) & 0x01u;
            uint32_t pixel_ofs = (uint32_t)(ctrl & 0x0fu);

            if (len == 7u) {
                uint8_t extra = 0;
                do {
                    if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                    extra = src[pos++];
                    if (PROVEN_CKD_ADD(&len, len, (size_t)extra)) {
                        return PROVEN_ERR_OVERFLOW;
                    }
                } while (extra == 255u);
            }
            if (is_alpha) {
                if (PROVEN_CKD_ADD(&len, len, 2u)) {
                    return PROVEN_ERR_OVERFLOW;
                }
            } else if (lz_type == RS_LZ_TYPE_RGB16) {
                if (PROVEN_CKD_ADD(&len, len, 1u)) {
                    return PROVEN_ERR_OVERFLOW;
                }
            }

            if (src_len - pos < 2u) return PROVEN_ERR_INVALID_FORMAT;
            uint8_t code = src[pos++];
            pixel_ofs += ((uint32_t)code << 4);

            code = src[pos++];
            uint8_t image_flag = (code >> 6) & 0x03u;
            uint32_t image_dist = 0u;

            if (pixel_flag == 0u) {
                image_dist = (uint32_t)(code & 0x3fu);
                if (src_len - pos < (size_t)image_flag) return PROVEN_ERR_INVALID_FORMAT;
                for (uint8_t i = 0u; i < image_flag; ++i) {
                    uint8_t b = src[pos++];
                    image_dist += ((uint32_t)b << (6u + 8u * (uint32_t)i));
                }
            } else {
                uint8_t long_pix = (code >> 5) & 0x01u;
                pixel_ofs += ((uint32_t)(code & 0x1fu) << 12u);
                if (src_len - pos < (size_t)image_flag) return PROVEN_ERR_INVALID_FORMAT;
                for (uint8_t i = 0u; i < image_flag; ++i) {
                    uint8_t b = src[pos++];
                    image_dist += ((uint32_t)b << (8u * (uint32_t)i));
                }
                if (long_pix != 0u) {
                    if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                    uint8_t b = src[pos++];
                    pixel_ofs += ((uint32_t)b << 17u);
                }
            }

            if (len > total_px - px_out) {
                return PROVEN_ERR_INVALID_FORMAT;
            }

            if (image_dist == 0u) {
                size_t ofs = (size_t)pixel_ofs + 1u;
                if (ofs > px_out) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
                if (is_alpha) {
                    for (size_t i = 0; i < len; ++i) {
                        out_bgra[(px_out + i) * 4u + 3u] = out_bgra[(px_out + i - ofs) * 4u + 3u];
                    }
                } else {
                    for (size_t i = 0; i < len; ++i) {
                        const uint8_t *ref = out_bgra + (px_out + i - ofs) * 4u;
                        uint8_t *dst = out_bgra + (px_out + i) * 4u;
                        dst[0] = ref[0];
                        dst[1] = ref[1];
                        dst[2] = ref[2];
                        dst[3] = ref[3];
                    }
                }
            } else {
                if (glz_dict == nullptr || (uint64_t)image_dist > glz_base_id) {
                    return PROVEN_ERR_NOT_FOUND;
                }
                const rs_glz_entry_t *ent = rs_glz_dict_find(glz_dict, glz_base_id - (uint64_t)image_dist);
                if (ent == nullptr || ent->bgra == nullptr) {
                    return PROVEN_ERR_NOT_FOUND;
                }
                size_t ent_px = ent->size / 4u;
                if ((size_t)pixel_ofs >= ent_px || len > ent_px - (size_t)pixel_ofs) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
                if (is_alpha) {
                    for (size_t i = 0; i < len; ++i) {
                        out_bgra[(px_out + i) * 4u + 3u] = ent->bgra[((size_t)pixel_ofs + i) * 4u + 3u];
                    }
                } else {
                    memcpy(out_bgra + px_out * 4u, ent->bgra + (size_t)pixel_ofs * 4u, len * 4u);
                    for (size_t i = 0; i < len; ++i) {
                        out_bgra[(px_out + i) * 4u + 3u] = 0xffu;
                    }
                }
            }
            px_out += len;
        }
    }

    if (out_consumed != nullptr) *out_consumed = pos;
    return PROVEN_OK;
}

/* Decode SPICE ONE_BYTE LZ stream (A8 alpha or PLT byte stream): min match len = 2 + 1?
 * Wait: in spice-common lz_compress/decompress for ONE_BYTE (A8/PLT8), match len = (ctrl >> 5) + 2
 * when bytes are copied 1-byte-at-a-time. */
static proven_err_t rs_lz_decode_byte_stream(
    const uint8_t *src,
    size_t src_len,
    size_t out_offset,
    size_t out_step,
    size_t total_elems,
    uint8_t *out_buf) {
    size_t pos = 0;
    size_t elem_out = 0;
    while (elem_out < total_elems) {
        if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
        uint8_t ctrl = src[pos++];
        if (ctrl < 32u) {
            size_t run = (size_t)ctrl + 1u;
            if (run > total_elems - elem_out || src_len - pos < run) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            for (size_t i = 0; i < run; ++i) {
                out_buf[(elem_out + i) * out_step + out_offset] = src[pos + i];
            }
            pos += run;
            elem_out += run;
        } else {
            size_t len = (size_t)(ctrl >> 5);
            size_t ofs = (size_t)(ctrl & 0x1fu) << 8;
            if (len == 7u) {
                uint8_t extra = 0;
                do {
                    if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                    extra = src[pos++];
                    if (PROVEN_CKD_ADD(&len, len, (size_t)extra)) {
                        return PROVEN_ERR_OVERFLOW;
                    }
                } while (extra == 255u);
            }
            if (PROVEN_CKD_ADD(&len, len, 2u)) {
                return PROVEN_ERR_OVERFLOW;
            }

            if (pos >= src_len) return PROVEN_ERR_INVALID_FORMAT;
            ofs += (size_t)src[pos++];
            if (ofs == ((31u << 8) | 255u)) {
                if (src_len - pos < 2u) return PROVEN_ERR_INVALID_FORMAT;
                ofs += (size_t)rs_get_u16_be(src + pos);
                pos += 2u;
            }
            ofs += 1u;

            if (ofs == 0u || ofs > elem_out || len > total_elems - elem_out) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            for (size_t i = 0; i < len; ++i) {
                out_buf[(elem_out + i) * out_step + out_offset] =
                    out_buf[(elem_out + i - ofs) * out_step + out_offset];
            }
            elem_out += len;
        }
    }
    return PROVEN_OK;
}

/* Placeholder removed: rs_flip_bgra_top_down moved above rs_lz_decode_rgb_stream */

static proven_err_t rs_decode_lz_plt_payload(
    proven_allocator_t alloc,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_palette_cache_t *pal_cache,
    uint8_t *out_bgra,
    size_t out_size) {
    size_t rem = msg.size - payload_off;
    const uint8_t *p = msg.ptr + payload_off;
    /* flags(1) + data_size(4) = 5 bytes minimum */
    if (rem < 5u) return PROVEN_ERR_INVALID_FORMAT;
    uint8_t flags = p[0];
    uint32_t data_size = rs_get_u32_le(p + 1);
    size_t cur = 5u;

    uint32_t pal_ents[256] = { 0 };
    uint16_t num_pal = 0u;
    if ((flags & RS_SPICE_BITMAP_FLAG_PAL_FROM_CACHE) != 0u) {
        if (pal_cache == nullptr) return PROVEN_ERR_UNSUPPORTED;
        if (rem - cur < 8u) return PROVEN_ERR_INVALID_FORMAT;
        uint64_t pal_id = rs_get_u64_le(p + cur);
        cur += 8u;
        const rs_palette_entry_t *pe = rs_palette_cache_find(pal_cache, pal_id);
        if (pe == nullptr) return PROVEN_ERR_NOT_FOUND;
        num_pal = pe->num_ents;
        if (num_pal > 0u) {
            memcpy(pal_ents, pe->ents, (size_t)num_pal * sizeof(uint32_t));
        }
    } else {
        if (rem - cur < 4u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t pal_off = rs_get_u32_le(p + cur);
        cur += 4u;
        if (pal_off != 0u) {
            if ((size_t)pal_off > msg.size || msg.size - (size_t)pal_off < 10u) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            const uint8_t *pp = msg.ptr + pal_off;
            uint64_t pal_unique = rs_get_u64_le(pp + 0);
            num_pal = rs_get_u16_le(pp + 8);
            if (num_pal > 256u) return PROVEN_ERR_INVALID_FORMAT;
            size_t pal_bytes = (size_t)num_pal * 4u;
            if (msg.size - ((size_t)pal_off + 10u) < pal_bytes) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            for (uint16_t i = 0; i < num_pal; ++i) {
                pal_ents[i] = rs_get_u32_le(pp + 10u + (size_t)i * 4u);
            }
            if ((flags & RS_SPICE_BITMAP_FLAG_PAL_CACHE_ME) != 0u && pal_cache != nullptr) {
                rs_palette_cache_put(alloc, pal_cache, pal_unique, pal_ents, num_pal);
            }
        }
    }
    if (rem - cur < (size_t)data_size) return PROVEN_ERR_INVALID_FORMAT;

    const uint8_t *blob = p + cur;
    if (data_size < 28u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t magic = rs_get_u32_le(blob + 0);
    uint32_t ver = rs_get_u32_be(blob + 4);
    uint32_t lz_type_u32 = rs_get_u32_be(blob + 8);
    uint32_t w = rs_get_u32_be(blob + 12);
    uint32_t h = rs_get_u32_be(blob + 16);
    uint32_t stride = rs_get_u32_be(blob + 20);
    uint32_t top_down = rs_get_u32_be(blob + 24);
    if (magic != RS_LZ_MAGIC_LE || (ver >> 16) != 1u || w != expected_w || h != expected_h || stride == 0u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (expected_w == 0u || expected_h == 0u ||
        expected_w > (uint32_t)(INT32_MAX / 4) || expected_h > (uint32_t)INT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }

    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    size_t min_row = 0u;
    switch (lz_type_u32) {
    case RS_LZ_TYPE_PLT8: min_row = (size_t)w; break;
    case RS_LZ_TYPE_PLT4_LE:
    case RS_LZ_TYPE_PLT4_BE: min_row = ((size_t)w + 1u) / 2u; break;
    case RS_LZ_TYPE_PLT1_LE:
    case RS_LZ_TYPE_PLT1_BE: min_row = ((size_t)w + 7u) / 8u; break;
    default: return PROVEN_ERR_UNSUPPORTED;
    }
    if ((size_t)stride < min_row) return PROVEN_ERR_INVALID_FORMAT;

    size_t raw_bytes = 0;
    if (PROVEN_CKD_MUL(&raw_bytes, (size_t)stride, (size_t)h) || raw_bytes > (64u * 1024u * 1024u)) {
        return PROVEN_ERR_OVERFLOW;
    }
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t idx_mem = alloc.alloc_fn(alloc.ctx, raw_bytes, 16u);
    if (!proven_is_ok(idx_mem.err)) return idx_mem.err;

    err = rs_lz_decode_byte_stream(blob + 28u, (size_t)data_size - 28u, 0u, 1u, raw_bytes, idx_mem.value.ptr);
    if (proven_is_ok(err)) {
        size_t dst_stride = (size_t)w * 4u;
        for (uint32_t y = 0; y < h; ++y) {
            uint32_t dst_y = (top_down != 0u) ? y : (h - 1u - y);
            const uint8_t *srow = idx_mem.value.ptr + (size_t)y * (size_t)stride;
            uint8_t *drow = out_bgra + (size_t)dst_y * dst_stride;
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t idx = 0u;
                if (lz_type_u32 == RS_LZ_TYPE_PLT8) {
                    idx = srow[x];
                } else if (lz_type_u32 == RS_LZ_TYPE_PLT4_BE) {
                    uint8_t b = srow[x >> 1];
                    idx = ((x & 1u) == 0u) ? (b >> 4) : (b & 0x0fu);
                } else if (lz_type_u32 == RS_LZ_TYPE_PLT4_LE) {
                    uint8_t b = srow[x >> 1];
                    idx = ((x & 1u) == 0u) ? (b & 0x0fu) : (b >> 4);
                } else if (lz_type_u32 == RS_LZ_TYPE_PLT1_BE) {
                    uint8_t b = srow[x >> 3];
                    idx = (b >> (7u - (x & 7u))) & 1u;
                } else {
                    uint8_t b = srow[x >> 3];
                    idx = (b >> (x & 7u)) & 1u;
                }
                uint32_t c = (idx < num_pal)
                    ? pal_ents[idx]
                    : ((lz_type_u32 == RS_LZ_TYPE_PLT1_BE || lz_type_u32 == RS_LZ_TYPE_PLT1_LE)
                           ? (idx != 0u ? 0xffffffffu : 0xff000000u)
                           : 0u);
                rs_put_u32_le(drow + (size_t)x * 4u, c | 0xff000000u);
            }
        }
    }
    alloc.free_fn(alloc.ctx, idx_mem.value.ptr);
    return err;
}

static proven_err_t rs_decode_lz_blob(
    proven_allocator_t alloc,
    bool is_glz,
    uint64_t image_id,
    proven_mem_view_t blob,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_glz_dict_t *glz_dict,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha) {
    size_t hdr_min = is_glz ? 33u : 28u;
    if (blob.ptr == nullptr || blob.size < hdr_min) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint32_t magic = rs_get_u32_le(blob.ptr + 0);
    uint32_t ver = rs_get_u32_be(blob.ptr + 4);
    uint8_t lz_type = 0u;
    uint32_t w = 0u;
    uint32_t h = 0u;
    uint32_t stride = 0u;
    uint32_t top_down = 0u;
    uint64_t glz_id = image_id;
    uint32_t win_head_dist = 0u;
    size_t pos = 0u;

    if (is_glz) {
        uint8_t type_byte = blob.ptr[8];
        lz_type = type_byte & 0x0fu;
        top_down = (type_byte >> 4) & 0x01u;
        w = rs_get_u32_be(blob.ptr + 9);
        h = rs_get_u32_be(blob.ptr + 13);
        stride = rs_get_u32_be(blob.ptr + 17);
        glz_id = rs_get_u64_be(blob.ptr + 21);
        win_head_dist = rs_get_u32_be(blob.ptr + 29);
        pos = 33u;
    } else {
        uint32_t lz_type_u32 = rs_get_u32_be(blob.ptr + 8);
        if (lz_type_u32 > 0xffu) {
            return PROVEN_ERR_UNSUPPORTED;
        }
        lz_type = (uint8_t)lz_type_u32;
        w = rs_get_u32_be(blob.ptr + 12);
        h = rs_get_u32_be(blob.ptr + 16);
        stride = rs_get_u32_be(blob.ptr + 20);
        top_down = rs_get_u32_be(blob.ptr + 24);
        pos = 28u;
    }
    (void)stride;

    if (magic != RS_LZ_MAGIC_LE || (ver >> 16) != 1u || w != expected_w || h != expected_h) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    if (expected_w > (uint32_t)(INT32_MAX / 4)) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    if (lz_type != RS_LZ_TYPE_RGB32 &&
        lz_type != RS_LZ_TYPE_RGB24 &&
        lz_type != RS_LZ_TYPE_RGB16 &&
        lz_type != RS_LZ_TYPE_RGBA) {
        return PROVEN_ERR_UNSUPPORTED;
    }

    size_t consumed = 0;
    bool is_rgba = (lz_type == RS_LZ_TYPE_RGBA);
    if (out_has_alpha != nullptr) *out_has_alpha = is_rgba;
    uint8_t rgb_wire_type = is_rgba ? RS_LZ_TYPE_RGB32 : lz_type;

    if (is_glz) {
        err = rs_glz_decode_stream(
            blob.ptr + pos,
            blob.size - pos,
            &consumed,
            rgb_wire_type,
            false,
            w,
            h,
            glz_dict,
            glz_id,
            out_bgra);
        if (!proven_is_ok(err)) {
            return err;
        }
        if (is_rgba) {
            err = rs_glz_decode_stream(
                blob.ptr + pos + consumed,
                blob.size - pos - consumed,
                nullptr,
                RS_LZ_TYPE_RGBA,
                true,
                w,
                h,
                glz_dict,
                glz_id,
                out_bgra);
            if (!proven_is_ok(err)) {
                return err;
            }
        }
        if (glz_dict != nullptr) {
            uint64_t min_keep = (glz_id >= (uint64_t)win_head_dist)
                ? (glz_id - (uint64_t)win_head_dist)
                : 0u;
            rs_glz_dict_evict_window(alloc, glz_dict, min_keep);
            rs_glz_dict_insert(alloc, glz_dict, glz_id, out_bgra, needed_out, w, h);
        }
        if (top_down == 0u) {
            rs_flip_bgra_top_down(out_bgra, w, h);
        }
    } else {
        err = rs_lz_decode_rgb_stream(
            blob.ptr + pos,
            blob.size - pos,
            &consumed,
            rgb_wire_type,
            w,
            h,
            is_rgba ? true : (top_down != 0u), /* defer vertical flip until alpha is decoded */
            out_bgra);
        if (!proven_is_ok(err)) {
            return err;
        }
        if (is_rgba) {
            size_t total_px = (size_t)w * (size_t)h;
            err = rs_lz_decode_byte_stream(
                blob.ptr + pos + consumed,
                blob.size - pos - consumed,
                3u, 4u, total_px, out_bgra);
            if (!proven_is_ok(err)) {
                return err;
            }
            if (top_down == 0u) {
                rs_flip_bgra_top_down(out_bgra, w, h);
            }
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_decode_lz_ex(
    proven_allocator_t alloc,
    uint8_t image_type,
    uint64_t image_id,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_glz_dict_t *glz_dict,
    rs_palette_cache_t *pal_cache,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha) {
    if (out_has_alpha != nullptr) *out_has_alpha = false;
    if (msg.ptr == nullptr || out_bgra == nullptr || payload_off > msg.size) {
        return PROVEN_ERR_INVALID_ARG;
    }
    size_t rem = msg.size - payload_off;
    const uint8_t *p = msg.ptr + payload_off;

    if (image_type == RS_SPICE_IMAGE_TYPE_LZ_PLT) {
        return rs_decode_lz_plt_payload(
            alloc, msg, payload_off, expected_w, expected_h, pal_cache, out_bgra, out_size);
    }

    if (image_type == RS_SPICE_IMAGE_TYPE_LZ_RGB || image_type == RS_SPICE_IMAGE_TYPE_GLZ_RGB) {
        if (rem < 4u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t dsize = rs_get_u32_le(p);
        if (rem - 4u < (size_t)dsize) return PROVEN_ERR_INVALID_FORMAT;
        return rs_decode_lz_blob(
            alloc,
            image_type == RS_SPICE_IMAGE_TYPE_GLZ_RGB,
            image_id,
            (proven_mem_view_t){ .ptr = p + 4u, .size = dsize },
            expected_w,
            expected_h,
            glz_dict,
            out_bgra,
            out_size,
            out_has_alpha);
    }

    if (image_type == RS_SPICE_IMAGE_TYPE_ZLIB_GLZ_RGB) {
        if (rem < 8u || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_FORMAT;
        if (expected_w == 0u || expected_h == 0u ||
            expected_w > (uint32_t)(INT32_MAX / 4) || expected_h > (uint32_t)INT32_MAX) {
            return PROVEN_ERR_OVERFLOW;
        }
        size_t px_bytes = 0u;
        size_t max_glz = 0u;
        if (PROVEN_CKD_MUL(&px_bytes, (size_t)expected_w, (size_t)expected_h) ||
            PROVEN_CKD_MUL(&px_bytes, px_bytes, 4u) ||
            PROVEN_CKD_ADD(&max_glz, px_bytes, 4096u)) {
            return PROVEN_ERR_OVERFLOW;
        }
        const size_t hard_cap = 64u * 1024u * 1024u;
        if (max_glz > hard_cap) {
            max_glz = hard_cap;
        }
        uint32_t glz_size = rs_get_u32_le(p);
        uint32_t zlib_size = rs_get_u32_le(p + 4);
        if (glz_size < 33u || (size_t)glz_size > max_glz || rem - 8u < (size_t)zlib_size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_result_mem_mut_t glz_buf = alloc.alloc_fn(alloc.ctx, glz_size, 1u);
        if (!proven_is_ok(glz_buf.err)) return glz_buf.err;
        proven_size_t written = 0;
        proven_err_t err = proven_inflate_all(
            alloc,
            PROVEN_DEFLATE_ZLIB,
            (proven_mem_view_t){ .ptr = p + 8u, .size = zlib_size },
            glz_buf.value,
            &written,
            nullptr);
        if (proven_is_ok(err)) {
            err = rs_decode_lz_blob(
                alloc,
                true,
                image_id,
                (proven_mem_view_t){ .ptr = glz_buf.value.ptr, .size = written },
                expected_w,
                expected_h,
                glz_dict,
                out_bgra,
                out_size,
                out_has_alpha);
        }
        alloc.free_fn(alloc.ctx, glz_buf.value.ptr);
        return err;
    }

    return PROVEN_ERR_UNSUPPORTED;
}

proven_err_t rs_decode_lz(
    proven_allocator_t alloc,
    uint8_t image_type,
    uint64_t image_id,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_glz_dict_t *glz_dict,
    uint8_t *out_bgra,
    size_t out_size) {
    return rs_decode_lz_ex(
        alloc, image_type, image_id, msg, payload_off,
        expected_w, expected_h, glz_dict, nullptr, out_bgra, out_size, nullptr);
}

static proven_err_t rs_lz4_decompress_block(
    const uint8_t *src,
    size_t src_len,
    uint8_t *dst_base,
    size_t dst_start,
    size_t dst_cap,
    size_t *out_written) {
    size_t ip = 0;
    size_t op = dst_start;

    while (ip < src_len) {
        uint8_t token = src[ip++];
        size_t lit_len = (size_t)(token >> 4);
        if (lit_len == 15u) {
            uint8_t s = 0;
            do {
                if (ip >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                s = src[ip++];
                if (PROVEN_CKD_ADD(&lit_len, lit_len, (size_t)s)) {
                    return PROVEN_ERR_OVERFLOW;
                }
            } while (s == 255u);
        }
        if (src_len - ip < lit_len || dst_cap - op < lit_len) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        if (lit_len > 0) {
            memcpy(dst_base + op, src + ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }
        if (ip >= src_len) {
            break;
        }
        if (src_len - ip < 2u) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint16_t offset = rs_get_u16_le(src + ip);
        ip += 2u;
        if (offset == 0u || (size_t)offset > op) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        size_t match_len = (size_t)(token & 0x0fu) + 4u;
        if ((token & 0x0fu) == 15u) {
            uint8_t s = 0;
            do {
                if (ip >= src_len) return PROVEN_ERR_INVALID_FORMAT;
                s = src[ip++];
                if (PROVEN_CKD_ADD(&match_len, match_len, (size_t)s)) {
                    return PROVEN_ERR_OVERFLOW;
                }
            } while (s == 255u);
        }
        if (dst_cap - op < match_len) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        for (size_t i = 0; i < match_len; ++i) {
            dst_base[op + i] = dst_base[op + i - (size_t)offset];
        }
        op += match_len;
    }

    if (out_written != nullptr) *out_written = op - dst_start;
    return PROVEN_OK;
}

proven_err_t rs_decode_lz4_ex(
    proven_allocator_t alloc,
    proven_mem_view_t payload,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha) {
    if (out_has_alpha != nullptr) *out_has_alpha = false;
    if (payload.ptr == nullptr || out_bgra == nullptr || expected_w == 0u || expected_h == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (expected_w > (uint32_t)(INT32_MAX / 4) || expected_h > (uint32_t)INT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    /* SPICE LZ4 payload: top_down(1) + spice_format(1) + [blk_size(4 BE) + block]... */
    if (payload.size < 2u) return PROVEN_ERR_INVALID_FORMAT;
    bool top_down = payload.ptr[0] != 0u;
    uint8_t spice_fmt = payload.ptr[1];
    size_t pos = 2u;

    size_t bpp = 0u;
    switch (spice_fmt) {
    case RS_SPICE_BITMAP_FMT_16BIT: bpp = 2u; break;
    case RS_SPICE_BITMAP_FMT_24BIT: bpp = 3u; break;
    case RS_SPICE_BITMAP_FMT_32BIT: bpp = 4u; break;
    case RS_SPICE_BITMAP_FMT_RGBA:  bpp = 4u; break;
    default: return PROVEN_ERR_UNSUPPORTED;
    }

    size_t total_px = 0u;
    size_t raw_bytes = 0u;
    if (PROVEN_CKD_MUL(&total_px, (size_t)expected_w, (size_t)expected_h) ||
        PROVEN_CKD_MUL(&raw_bytes, total_px, bpp)) {
        return PROVEN_ERR_OVERFLOW;
    }

    uint8_t *raw_buf = out_bgra;
    bool raw_owned = false;
    if (bpp < 4u) {
        if (!proven_alloc_is_valid(alloc)) {
            return PROVEN_ERR_INVALID_ARG;
        }
        proven_result_mem_mut_t raw_mem = alloc.alloc_fn(alloc.ctx, raw_bytes, 16u);
        if (!proven_is_ok(raw_mem.err)) {
            return raw_mem.err;
        }
        raw_buf = raw_mem.value.ptr;
        raw_owned = true;
    }

    size_t total_written = 0u;
    do {
        if (payload.size - pos < 4u) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        uint32_t blk_sz = rs_get_u32_be(payload.ptr + pos);
        pos += 4u;
        if (blk_sz == 0u || payload.size - pos < (size_t)blk_sz) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        size_t blk_written = 0u;
        err = rs_lz4_decompress_block(
            payload.ptr + pos, (size_t)blk_sz,
            raw_buf, total_written, raw_bytes, &blk_written);
        if (!proven_is_ok(err) || blk_written == 0u) {
            if (proven_is_ok(err)) {
                err = PROVEN_ERR_INVALID_FORMAT;
            }
            break;
        }
        total_written += blk_written;
        pos += (size_t)blk_sz;
    } while (pos < payload.size);

    if (proven_is_ok(err) && total_written != raw_bytes) {
        err = PROVEN_ERR_INVALID_FORMAT;
    }

    if (proven_is_ok(err)) {
        if (out_has_alpha != nullptr) {
            *out_has_alpha = (spice_fmt == RS_SPICE_BITMAP_FMT_RGBA);
        }
        if (spice_fmt == RS_SPICE_BITMAP_FMT_32BIT) {
            for (size_t i = 0u; i < total_px; ++i) {
                out_bgra[i * 4u + 3u] = 0xffu;
            }
            if (!top_down) {
                rs_flip_bgra_top_down(out_bgra, expected_w, expected_h);
            }
        } else if (spice_fmt == RS_SPICE_BITMAP_FMT_RGBA) {
            if (!top_down) {
                rs_flip_bgra_top_down(out_bgra, expected_w, expected_h);
            }
        } else {
            size_t src_stride = (size_t)expected_w * bpp;
            size_t dst_stride = (size_t)expected_w * 4u;
            for (uint32_t y = 0u; y < expected_h; ++y) {
                uint32_t dst_y = top_down ? y : (expected_h - 1u - y);
                const uint8_t *srow = raw_buf + (size_t)y * src_stride;
                uint8_t *drow = out_bgra + (size_t)dst_y * dst_stride;
                for (uint32_t x = 0u; x < expected_w; ++x) {
                    uint8_t *dst = drow + (size_t)x * 4u;
                    if (spice_fmt == RS_SPICE_BITMAP_FMT_24BIT) {
                        const uint8_t *src = srow + (size_t)x * 3u;
                        dst[0] = src[0];
                        dst[1] = src[1];
                        dst[2] = src[2];
                        dst[3] = 0xffu;
                    } else {
                        uint16_t v = rs_get_u16_le(srow + (size_t)x * 2u);
                        uint32_t b = (v & 0x1fu);
                        uint32_t g = ((v >> 5) & 0x1fu);
                        uint32_t r = ((v >> 10) & 0x1fu);
                        dst[0] = (uint8_t)((b << 3) | (b >> 2));
                        dst[1] = (uint8_t)((g << 3) | (g >> 2));
                        dst[2] = (uint8_t)((r << 3) | (r >> 2));
                        dst[3] = 0xffu;
                    }
                }
            }
        }
    }

    if (raw_owned) {
        alloc.free_fn(alloc.ctx, raw_buf);
    }
    return err;
}

proven_err_t rs_decode_lz4(
    proven_allocator_t alloc,
    proven_mem_view_t payload,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    return rs_decode_lz4_ex(alloc, payload, expected_w, expected_h, out_bgra, out_size, nullptr);
}

proven_err_t rs_decode_lz_alpha(
    proven_mem_view_t alpha_lz,
    uint32_t expected_w,
    uint32_t expected_h,
    bool top_down,
    uint8_t *out_bgra,
    size_t out_size) {
    if (alpha_lz.ptr == nullptr || out_bgra == nullptr || expected_w == 0u || expected_h == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (expected_w > (uint32_t)(INT32_MAX / 4) || expected_h > (uint32_t)INT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0u;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    /* SPICE JPEG_ALPHA tail carries a 28-byte "  ZL" header ahead of the compressed alpha stream */
    if (alpha_lz.size < 28u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t magic = rs_get_u32_le(alpha_lz.ptr + 0u);
    uint32_t ver = rs_get_u32_be(alpha_lz.ptr + 4u);
    uint32_t lz_type = rs_get_u32_be(alpha_lz.ptr + 8u);
    uint32_t w = rs_get_u32_be(alpha_lz.ptr + 12u);
    uint32_t h = rs_get_u32_be(alpha_lz.ptr + 16u);
    uint32_t stride = rs_get_u32_be(alpha_lz.ptr + 20u);
    uint32_t lz_top_down = rs_get_u32_be(alpha_lz.ptr + 24u);

    if (magic != RS_LZ_MAGIC_LE || (ver >> 16) != 1u || w != expected_w || h != expected_h) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (lz_type != RS_LZ_TYPE_XXXA && lz_type != RS_LZ_TYPE_A8) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    size_t min_stride = (lz_type == RS_LZ_TYPE_XXXA)
        ? ((size_t)expected_w * 4u)
        : (size_t)expected_w;
    if ((size_t)stride < min_stride || (lz_top_down != 0u) != top_down) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    size_t total_px = (size_t)expected_w * (size_t)expected_h;
    err = rs_lz_decode_byte_stream(
        alpha_lz.ptr + 28u, alpha_lz.size - 28u, 3u, 4u, total_px, out_bgra);
    if (!proven_is_ok(err)) return err;

    if (!top_down && expected_h > 1u) {
        size_t row_bytes = (size_t)expected_w * 4u;
        for (uint32_t y = 0u; y < expected_h / 2u; ++y) {
            uint8_t *top_row = out_bgra + (size_t)y * row_bytes;
            uint8_t *bot_row = out_bgra + (size_t)(expected_h - 1u - y) * row_bytes;
            for (uint32_t x = 0u; x < expected_w; ++x) {
                size_t ao = (size_t)x * 4u + 3u;
                uint8_t tmp = top_row[ao];
                top_row[ao] = bot_row[ao];
                bot_row[ao] = tmp;
            }
        }
    }
    return PROVEN_OK;
}
