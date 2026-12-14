/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include "rs_core.h"
#include "rs_wire.h"

#include <limits.h>
#include <string.h>

typedef struct {
    uint8_t  type;
    uint32_t color;
    uint32_t pat_off;
    int32_t  pat_x;
    int32_t  pat_y;
} rs_brush_t;

rs_spice_rect_t rs_read_rect(const uint8_t *p) {
    return (rs_spice_rect_t){
        .top = rs_get_i32_le(p + 0),
        .left = rs_get_i32_le(p + 4),
        .bottom = rs_get_i32_le(p + 8),
        .right = rs_get_i32_le(p + 12),
    };
}

rs_spice_rect_t rs_intersect_rect(rs_spice_rect_t a, rs_spice_rect_t b) {
    return (rs_spice_rect_t){
        .top = a.top > b.top ? a.top : b.top,
        .left = a.left > b.left ? a.left : b.left,
        .bottom = a.bottom < b.bottom ? a.bottom : b.bottom,
        .right = a.right < b.right ? a.right : b.right,
    };
}

proven_err_t rs_parse_clip(
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_clip_list_t *out_clip) {
    memset(out_clip, 0, sizeof(*out_clip));
    if (*io_pos >= msg.size) return PROVEN_ERR_INVALID_FORMAT;
    uint8_t ctype = msg.ptr[(*io_pos)++];
    if (ctype == RS_SPICE_CLIP_NONE) {
        return PROVEN_OK;
    }
    if (ctype != RS_SPICE_CLIP_RECTS) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (msg.size - *io_pos < 4u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t rects_off = rs_get_u32_le(msg.ptr + *io_pos);
    *io_pos += 4u;
    if (rects_off == 0u) return PROVEN_OK;
    if ((size_t)rects_off > msg.size || msg.size - (size_t)rects_off < 4u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t num = rs_get_u32_le(msg.ptr + rects_off);
    if (num > RS_DISPLAY_MAX_CLIP_RECTS) return PROVEN_ERR_OVERFLOW;
    size_t need = 0;
    if (PROVEN_CKD_MUL(&need, (size_t)num, 16u) ||
        msg.size - ((size_t)rects_off + 4u) < need) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    out_clip->has_clip = true;
    out_clip->count = num;
    for (uint32_t i = 0; i < num; ++i) {
        out_clip->rects[i] = rs_read_rect(msg.ptr + rects_off + 4u + (size_t)i * 16u);
    }
    return PROVEN_OK;
}

proven_err_t rs_parse_display_base(
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_display_base_t *out) {
    if (msg.size - *io_pos < 20u) return PROVEN_ERR_INVALID_FORMAT;
    out->surface_id = rs_get_u32_le(msg.ptr + *io_pos);
    out->box = rs_read_rect(msg.ptr + *io_pos + 4u);
    *io_pos += 20u;
    return rs_parse_clip(msg, io_pos, &out->clip);
}

static proven_err_t rs_parse_brush(
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_brush_t *out) {
    memset(out, 0, sizeof(*out));
    if (*io_pos >= msg.size) return PROVEN_ERR_INVALID_FORMAT;
    out->type = msg.ptr[(*io_pos)++];
    if (out->type == RS_SPICE_BRUSH_NONE) {
        return PROVEN_OK;
    }
    if (out->type == RS_SPICE_BRUSH_SOLID) {
        if (msg.size - *io_pos < 4u) return PROVEN_ERR_INVALID_FORMAT;
        out->color = rs_get_u32_le(msg.ptr + *io_pos);
        *io_pos += 4u;
        return PROVEN_OK;
    }
    if (out->type == RS_SPICE_BRUSH_PATTERN) {
        if (msg.size - *io_pos < 12u) return PROVEN_ERR_INVALID_FORMAT;
        out->pat_off = rs_get_u32_le(msg.ptr + *io_pos);
        out->pat_x = rs_get_i32_le(msg.ptr + *io_pos + 4u);
        out->pat_y = rs_get_i32_le(msg.ptr + *io_pos + 8u);
        *io_pos += 12u;
        return PROVEN_OK;
    }
    return PROVEN_ERR_INVALID_FORMAT;
}

static uint32_t rs_apply_rop_px(uint32_t dst_px, uint32_t src_px, uint16_t rop) {
    uint32_t s = ((rop & RS_SPICE_ROPD_INVERS_SRC) != 0u) ? (~src_px) : src_px;
    uint32_t d = ((rop & RS_SPICE_ROPD_INVERS_DEST) != 0u) ? (~dst_px) : dst_px;
    uint32_t res = s;

    if ((rop & RS_SPICE_ROPD_OP_BLACKNESS) != 0u) {
        res = 0x00000000u;
    } else if ((rop & RS_SPICE_ROPD_OP_WHITENESS) != 0u) {
        res = 0x00ffffffu;
    } else if ((rop & RS_SPICE_ROPD_OP_INVERS) != 0u) {
        res = ~d;
    } else if ((rop & RS_SPICE_ROPD_OP_OR) != 0u) {
        res = s | d;
    } else if ((rop & RS_SPICE_ROPD_OP_AND) != 0u) {
        res = s & d;
    } else if ((rop & RS_SPICE_ROPD_OP_XOR) != 0u) {
        res = s ^ d;
    }

    if ((rop & RS_SPICE_ROPD_INVERS_RES) != 0u) {
        res = ~res;
    }
    return (res & 0x00ffffffu) | 0xff000000u;
}

void rs_fill_rect_clipped(
    rs_display_state_t *st,
    rs_surface_t *dst,
    rs_spice_rect_t box,
    const rs_clip_list_t *clip,
    uint32_t color,
    uint16_t rop) {
    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t base_r = rs_intersect_rect(box, surf_r);
    if (base_r.left >= base_r.right || base_r.top >= base_r.bottom) return;

    size_t n_clips = clip->has_clip ? clip->count : 1u;
    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = clip->has_clip ? rs_intersect_rect(base_r, clip->rects[ci]) : base_r;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;

        for (int32_t y = cr.top; y < cr.bottom; ++y) {
            uint8_t *row = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
            for (int32_t x = cr.left; x < cr.right; ++x) {
                uint8_t *pxp = row + (size_t)x * 4u;
                uint32_t dpx = rs_get_u32_le(pxp);
                uint32_t rpx = rs_apply_rop_px(dpx, color, rop);
                rs_put_u32_le(pxp, rpx);
            }
        }
        rs_mark_dirty(st, dst, cr);
    }
}

void rs_blit_clipped(
    rs_display_state_t *st,
    rs_surface_t *dst,
    rs_spice_rect_t box,
    const rs_clip_list_t *clip,
    const uint8_t *src_bgra,
    uint32_t src_w,
    uint32_t src_h,
    rs_spice_rect_t src_area,
    uint16_t rop,
    bool alpha_blend,
    uint8_t global_alpha,
    bool has_colorkey,
    uint32_t transparent_rgb) {
    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t base_r = rs_intersect_rect(box, surf_r);
    if (base_r.left >= base_r.right || base_r.top >= base_r.bottom) return;

    int64_t box_w = (int64_t)box.right - (int64_t)box.left;
    int64_t box_h = (int64_t)box.bottom - (int64_t)box.top;
    int64_t sa_w = (int64_t)src_area.right - (int64_t)src_area.left;
    int64_t sa_h = (int64_t)src_area.bottom - (int64_t)src_area.top;
    if (box_w <= 0 || box_h <= 0 || sa_w <= 0 || sa_h <= 0) return;

    uint32_t key_rgb = transparent_rgb & 0x00ffffffu;
    size_t n_clips = clip->has_clip ? clip->count : 1u;
    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = clip->has_clip ? rs_intersect_rect(base_r, clip->rects[ci]) : base_r;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;

        for (int32_t y = cr.top; y < cr.bottom; ++y) {
            int64_t dy = (int64_t)y - (int64_t)box.top;
            if (dy < 0) continue;
            int64_t sy = (int64_t)src_area.top + (int64_t)(((uint64_t)dy * (uint64_t)sa_h) / (uint64_t)box_h);
            if (sy < 0 || sy >= (int64_t)src_h) continue;
            uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
            const uint8_t *srow = src_bgra + (size_t)sy * (size_t)src_w * 4u;

            for (int32_t x = cr.left; x < cr.right; ++x) {
                int64_t dx = (int64_t)x - (int64_t)box.left;
                if (dx < 0) continue;
                int64_t sx = (int64_t)src_area.left + (int64_t)(((uint64_t)dx * (uint64_t)sa_w) / (uint64_t)box_w);
                if (sx < 0 || sx >= (int64_t)src_w) continue;
                const uint8_t *sp = srow + (size_t)sx * 4u;
                uint8_t *dp = drow + (size_t)x * 4u;

                if (has_colorkey) {
                    uint32_t spx = rs_get_u32_le(sp);
                    if ((spx & 0x00ffffffu) == key_rgb) continue;
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 0xffu;
                } else if (alpha_blend) {
                    uint32_t a = ((uint32_t)sp[3] * (uint32_t)global_alpha) / 255u;
                    uint32_t inv = 255u - a;
                    dp[0] = (uint8_t)((sp[0] * a + dp[0] * inv) / 255u);
                    dp[1] = (uint8_t)((sp[1] * a + dp[1] * inv) / 255u);
                    dp[2] = (uint8_t)((sp[2] * a + dp[2] * inv) / 255u);
                    dp[3] = 0xffu;
                } else if (rop == RS_SPICE_ROPD_OP_PUT) {
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 0xffu;
                } else {
                    uint32_t dpx = rs_get_u32_le(dp);
                    uint32_t spx = rs_get_u32_le(sp);
                    rs_put_u32_le(dp, rs_apply_rop_px(dpx, spx, rop));
                }
            }
        }
        rs_mark_dirty(st, dst, cr);
    }
}

proven_err_t rs_decode_spice_image(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    size_t img_off,
    uint8_t **out_pixels,
    size_t *out_size,
    uint32_t *out_w,
    uint32_t *out_h,
    bool *out_owned) {
    *out_pixels = nullptr;
    *out_size = 0;
    *out_w = 0;
    *out_h = 0;
    *out_owned = false;

    if (img_off > msg.size || msg.size - img_off < 18u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    const uint8_t *desc = msg.ptr + img_off;
    uint64_t img_id = rs_get_u64_le(desc + 0);
    uint8_t img_type = desc[8];
    uint8_t img_flags = desc[9];
    uint32_t w = rs_get_u32_le(desc + 10);
    uint32_t h = rs_get_u32_le(desc + 14);
    size_t payload_off = img_off + 18u;

    if (img_type == RS_SPICE_IMAGE_TYPE_FROM_CACHE ||
        img_type == RS_SPICE_IMAGE_TYPE_FROM_CACHE_LOSSLESS) {
        rs_pixmap_entry_t *ent = rs_cache_find_mut(st, img_id);
        if (ent == nullptr) return PROVEN_ERR_NOT_FOUND;
        ent->seq = ++st->cache.next_seq;
        ++st->stats.img_cache_hits;
        *out_pixels = ent->pixels;
        *out_size = ent->size;
        *out_w = ent->width;
        *out_h = ent->height;
        *out_owned = false;
        return PROVEN_OK;
    }

    if (img_type == RS_SPICE_IMAGE_TYPE_SURFACE) {
        if (msg.size - payload_off < 4u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t sid = rs_get_u32_le(msg.ptr + payload_off);
        const rs_surface_t *s = rs_display_find_surface(st, sid);
        if (s == nullptr || s->pixels == nullptr) return PROVEN_ERR_NOT_FOUND;
        *out_pixels = s->pixels;
        *out_size = s->pixels_size;
        *out_w = s->width;
        *out_h = s->height;
        *out_owned = false;
        return PROVEN_OK;
    }

    if (w == 0 || h == 0 || w > (uint32_t)(INT32_MAX / 4) || h > (uint32_t)INT32_MAX) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (!proven_alloc_is_valid(st->alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    rs_surface_spec_t spec = {
        .width = w,
        .height = h,
        .stride = (int32_t)(w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t px_bytes = 0;
    proven_err_t err = rs_surface_validate(&spec, st->max_surface_bytes, &px_bytes);
    if (!proven_is_ok(err)) return err;

    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, px_bytes, 16u);
    if (!proven_is_ok(mem.err)) return mem.err;

    switch (img_type) {
    case RS_SPICE_IMAGE_TYPE_BITMAP:
        ++st->stats.img_bitmap;
        err = rs_decode_bitmap(msg, payload_off, w, h, mem.value.ptr, px_bytes);
        break;
    case RS_SPICE_IMAGE_TYPE_QUIC: {
        ++st->stats.img_quic;
        if (msg.size - payload_off < 4u) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        uint32_t qsize = rs_get_u32_le(msg.ptr + payload_off);
        if (msg.size - payload_off - 4u < (size_t)qsize) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        err = rs_decode_quic(
            st->alloc,
            (proven_mem_view_t){ .ptr = msg.ptr + payload_off + 4u, .size = qsize },
            w, h, mem.value.ptr, px_bytes);
        break;
    }
    case RS_SPICE_IMAGE_TYPE_LZ_RGB:
    case RS_SPICE_IMAGE_TYPE_LZ_PLT:
        ++st->stats.img_lz;
        err = rs_decode_lz(
            st->alloc, img_type, img_id, msg, payload_off, w, h,
            nullptr, mem.value.ptr, px_bytes);
        break;
    case RS_SPICE_IMAGE_TYPE_GLZ_RGB:
    case RS_SPICE_IMAGE_TYPE_ZLIB_GLZ_RGB:
        ++st->stats.img_glz;
        err = rs_decode_lz(
            st->alloc, img_type, img_id, msg, payload_off, w, h,
            &st->glz_dict, mem.value.ptr, px_bytes);
        break;
    case RS_SPICE_IMAGE_TYPE_LZ4: {
        ++st->stats.img_lz4;
        if (msg.size - payload_off < 4u) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        uint32_t dsize = rs_get_u32_le(msg.ptr + payload_off);
        if (msg.size - payload_off - 4u < (size_t)dsize) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        err = rs_decode_lz4(
            st->alloc,
            (proven_mem_view_t){ .ptr = msg.ptr + payload_off + 4u, .size = dsize },
            w, h, mem.value.ptr, px_bytes);
        break;
    }
    case RS_SPICE_IMAGE_TYPE_JPEG:
    case RS_SPICE_IMAGE_TYPE_JPEG_ALPHA: {
        ++st->stats.img_jpeg;
        size_t hdr_bytes = (img_type == RS_SPICE_IMAGE_TYPE_JPEG_ALPHA) ? 9u : 4u;
        if (msg.size - payload_off < hdr_bytes) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        uint8_t jflags = 0u;
        uint32_t jsize = 0u;
        uint32_t data_size = 0u;
        size_t joff = payload_off + hdr_bytes;
        if (img_type == RS_SPICE_IMAGE_TYPE_JPEG_ALPHA) {
            jflags = msg.ptr[payload_off];
            jsize = rs_get_u32_le(msg.ptr + payload_off + 1u);
            data_size = rs_get_u32_le(msg.ptr + payload_off + 5u);
            if (msg.size - joff < (size_t)data_size || jsize > data_size) {
                err = PROVEN_ERR_INVALID_FORMAT;
                break;
            }
        } else {
            jsize = rs_get_u32_le(msg.ptr + payload_off);
            if (msg.size - joff < (size_t)jsize) {
                err = PROVEN_ERR_INVALID_FORMAT;
                break;
            }
        }
        if (st->decode_jpeg_fn == nullptr) {
            err = PROVEN_ERR_UNSUPPORTED;
            break;
        }
        err = st->decode_jpeg_fn(
            st->cb_ctx,
            (proven_mem_view_t){ .ptr = msg.ptr + joff, .size = jsize },
            w, h, mem.value.ptr, px_bytes);
        if (proven_is_ok(err) && img_type == RS_SPICE_IMAGE_TYPE_JPEG_ALPHA && data_size > jsize) {
            err = rs_decode_lz_alpha(
                (proven_mem_view_t){
                    .ptr = msg.ptr + joff + jsize,
                    .size = (size_t)(data_size - jsize),
                },
                w, h, (jflags & 1u) != 0u, mem.value.ptr, px_bytes);
        }
        break;
    }
    default:
        err = PROVEN_ERR_UNSUPPORTED;
        break;
    }

    if (!proven_is_ok(err)) {
        st->stats.last_error_img_type = img_type;
        st->alloc.free_fn(st->alloc.ctx, mem.value.ptr);
        return err;
    }

    if ((img_flags & (RS_SPICE_IMAGE_FLAG_CACHE_ME | RS_SPICE_IMAGE_FLAG_CACHE_REPLACE_ME)) != 0u) {
        rs_cache_put(st, img_id, w, h, mem.value.ptr, px_bytes);
    }

    *out_pixels = mem.value.ptr;
    *out_size = px_bytes;
    *out_w = w;
    *out_h = h;
    *out_owned = true;
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_copy_like(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    bool has_brush) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(msg, &pos, &base);
    if (!proven_is_ok(err)) return err;

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) return PROVEN_ERR_NOT_FOUND;

    if (msg.size - pos < 20u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos);
    pos += 4u;
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos);
    pos += 16u;

    if (has_brush) {
        rs_brush_t brush;
        err = rs_parse_brush(msg, &pos, &brush);
        if (!proven_is_ok(err)) return err;
    }

    if (msg.size - pos < 16u) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t rop = rs_get_u16_le(msg.ptr + pos);
    if (src_bitmap_off == 0u) return PROVEN_ERR_INVALID_FORMAT;

    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned);
    if (!proven_is_ok(err)) {
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    rs_blit_clipped(
        st, dst, base.box, &base.clip, src_px, sw, sh, src_area, rop,
        false, 255u, false, 0u);
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_alpha_blend(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(msg, &pos, &base);
    if (!proven_is_ok(err)) return err;

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) return PROVEN_ERR_NOT_FOUND;

    if (msg.size - pos < 23u) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t alpha_flags = rs_get_u16_le(msg.ptr + pos);
    uint8_t alpha = msg.ptr[pos + 2u];
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos + 3u);
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos + 7u);
    (void)alpha_flags;
    if (src_bitmap_off == 0u) return PROVEN_ERR_INVALID_FORMAT;

    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned);
    if (!proven_is_ok(err)) {
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    rs_blit_clipped(
        st, dst, base.box, &base.clip, src_px, sw, sh, src_area, 0u,
        true, alpha, false, 0u);
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_transparent(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(msg, &pos, &base);
    if (!proven_is_ok(err)) return err;

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) return PROVEN_ERR_NOT_FOUND;

    /* src_bitmap(4) + src_area(16) + src_color(4) + true_color(4) = 28 bytes */
    if (msg.size - pos < 28u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos);
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos + 4u);
    uint32_t true_color = rs_get_u32_le(msg.ptr + pos + 24u);
    if (src_bitmap_off == 0u) return PROVEN_ERR_INVALID_FORMAT;

    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned);
    if (!proven_is_ok(err)) {
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    rs_blit_clipped(
        st, dst, base.box, &base.clip, src_px, sw, sh, src_area,
        RS_SPICE_ROPD_OP_PUT, false, 255u, true, true_color);
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_fill(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(msg, &pos, &base);
    if (!proven_is_ok(err)) return err;
    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) return PROVEN_ERR_NOT_FOUND;

    rs_brush_t brush;
    err = rs_parse_brush(msg, &pos, &brush);
    if (!proven_is_ok(err)) return err;
    if (msg.size - pos < 15u) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t rop = rs_get_u16_le(msg.ptr + pos);

    if (brush.type == RS_SPICE_BRUSH_SOLID) {
        rs_fill_rect_clipped(st, dst, base.box, &base.clip, brush.color, rop);
    } else if (brush.type == RS_SPICE_BRUSH_PATTERN && brush.pat_off != 0u) {
        uint8_t *pat_px = nullptr;
        size_t pat_sz = 0;
        uint32_t pw = 0, ph = 0;
        bool owned = false;
        err = rs_decode_spice_image(st, msg, brush.pat_off, &pat_px, &pat_sz, &pw, &ph, &owned);
        if (!proven_is_ok(err)) {
            if (err == PROVEN_ERR_UNSUPPORTED) {
                ++st->stats.unhandled_msgs;
                return PROVEN_OK;
            }
            return err;
        }
        if (pw > 0 && ph > 0) {
            rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
            rs_spice_rect_t base_r = rs_intersect_rect(base.box, surf_r);
            size_t n_clips = base.clip.has_clip ? base.clip.count : 1u;
            for (size_t ci = 0; ci < n_clips; ++ci) {
                rs_spice_rect_t cr = base.clip.has_clip
                    ? rs_intersect_rect(base_r, base.clip.rects[ci])
                    : base_r;
                if (cr.left >= cr.right || cr.top >= cr.bottom) continue;
                for (int32_t y = cr.top; y < cr.bottom; ++y) {
                    int64_t py_s = ((int64_t)y - (int64_t)brush.pat_y) % (int64_t)ph;
                    if (py_s < 0) py_s += (int64_t)ph;
                    uint32_t py = (uint32_t)py_s;
                    uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
                    const uint8_t *prow = pat_px + (size_t)py * (size_t)pw * 4u;
                    for (int32_t x = cr.left; x < cr.right; ++x) {
                        int64_t px_s = ((int64_t)x - (int64_t)brush.pat_x) % (int64_t)pw;
                        if (px_s < 0) px_s += (int64_t)pw;
                        uint32_t px = (uint32_t)px_s;
                        uint32_t c = rs_get_u32_le(prow + (size_t)px * 4u);
                        uint32_t d = rs_get_u32_le(drow + (size_t)x * 4u);
                        rs_put_u32_le(drow + (size_t)x * 4u, rs_apply_rop_px(d, c, rop));
                    }
                }
                rs_mark_dirty(st, dst, cr);
            }
        }
        if (owned && pat_px != nullptr) st->alloc.free_fn(st->alloc.ctx, pat_px);
    }
    ++st->stats.draw_fill;
    return PROVEN_OK;
}

proven_err_t rs_handle_copy_bits(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(msg, &pos, &base);
    if (!proven_is_ok(err)) return err;
    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) return PROVEN_ERR_NOT_FOUND;
    if (msg.size - pos < 8u) return PROVEN_ERR_INVALID_FORMAT;

    int32_t src_x = rs_get_i32_le(msg.ptr + pos);
    int32_t src_y = rs_get_i32_le(msg.ptr + pos + 4u);

    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t r = rs_intersect_rect(base.box, surf_r);
    if (r.left >= r.right || r.top >= r.bottom) return PROVEN_OK;

    int64_t dx = (int64_t)base.box.left - (int64_t)src_x;
    int64_t dy = (int64_t)base.box.top - (int64_t)src_y;

    int64_t dl = (int64_t)r.left;
    int64_t dt = (int64_t)r.top;
    int64_t dr = (int64_t)r.right;
    int64_t db = (int64_t)r.bottom;

    /* Clamp destination rect so both destination and source lie inside surface bounds */
    if (dl - dx < 0) dl = dx;
    if (dt - dy < 0) dt = dy;
    int64_t src_lim_r = dx + (int64_t)dst->width;
    int64_t src_lim_b = dy + (int64_t)dst->height;
    if (dr > src_lim_r) dr = src_lim_r;
    if (db > src_lim_b) db = src_lim_b;

    if (dl < 0) dl = 0;
    if (dt < 0) dt = 0;
    if (dr > (int64_t)dst->width) dr = (int64_t)dst->width;
    if (db > (int64_t)dst->height) db = (int64_t)dst->height;
    if (dl >= dr || dt >= db) return PROVEN_OK;

    rs_spice_rect_t clamped = { (int32_t)dt, (int32_t)dl, (int32_t)db, (int32_t)dr };
    size_t stride = (size_t)dst->width * 4u;
    bool top_to_bottom = (dy <= 0);
    size_t n_clips = base.clip.has_clip ? base.clip.count : 1u;
    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = base.clip.has_clip
            ? rs_intersect_rect(clamped, base.clip.rects[ci])
            : clamped;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;
        size_t w = (size_t)((int64_t)cr.right - (int64_t)cr.left);
        size_t row_bytes = w * 4u;
        int64_t ch = (int64_t)cr.bottom - (int64_t)cr.top;
        for (int64_t i = 0; i < ch; ++i) {
            int64_t y = top_to_bottom ? ((int64_t)cr.top + i) : ((int64_t)cr.bottom - 1 - i);
            int64_t sy = y - dy;
            uint8_t *dp = dst->pixels + (size_t)y * stride + (size_t)cr.left * 4u;
            const uint8_t *sp = dst->pixels + (size_t)sy * stride + (size_t)(cr.left - dx) * 4u;
            memmove(dp, sp, row_bytes);
        }
        rs_mark_dirty(st, dst, cr);
    }
    ++st->stats.copy_bits;
    return PROVEN_OK;
}
