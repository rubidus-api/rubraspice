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

void rs_clip_list_destroy(proven_allocator_t alloc, rs_clip_list_t *clip) {
    if (clip == nullptr) return;
    if (clip->dyn_rects != nullptr && proven_alloc_is_valid(alloc)) {
        alloc.free_fn(alloc.ctx, clip->dyn_rects);
    }
    memset(clip, 0, sizeof(*clip));
}

proven_err_t rs_parse_clip(
    proven_allocator_t alloc,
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
    /* spice.proto: `ClipRects rects @to_ptr` -- num_rects and the rects follow the type inline */
    if (msg.size - *io_pos < 4u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t num = rs_get_u32_le(msg.ptr + *io_pos);
    size_t rects_pos = *io_pos + 4u;
    if (num > RS_DISPLAY_MAX_CLIP_RECTS) return PROVEN_ERR_OVERFLOW;
    size_t need = 0u;
    if (PROVEN_CKD_MUL(&need, (size_t)num, 16u) || msg.size - rects_pos < need) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    *io_pos = rects_pos + need;

    rs_spice_rect_t *dst_rects = out_clip->inline_rects;
    if (num > RS_DISPLAY_INLINE_CLIP_RECTS) {
        if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
        size_t rbytes = 0u;
        if (PROVEN_CKD_MUL(&rbytes, (size_t)num, sizeof(rs_spice_rect_t))) {
            return PROVEN_ERR_OVERFLOW;
        }
        proven_result_mem_mut_t rmem = alloc.alloc_fn(alloc.ctx, rbytes, 8u);
        if (!proven_is_ok(rmem.err)) return rmem.err;
        out_clip->dyn_rects = (rs_spice_rect_t *)rmem.value.ptr;
        dst_rects = out_clip->dyn_rects;
    }
    out_clip->has_clip = true;
    out_clip->count = num;
    for (uint32_t i = 0; i < num; ++i) {
        dst_rects[i] = rs_read_rect(msg.ptr + rects_pos + (size_t)i * 16u);
    }
    return PROVEN_OK;
}

proven_err_t rs_parse_display_base(
    proven_allocator_t alloc,
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_display_base_t *out) {
    memset(out, 0, sizeof(*out));
    if (msg.size - *io_pos < 20u) return PROVEN_ERR_INVALID_FORMAT;
    out->surface_id = rs_get_u32_le(msg.ptr + *io_pos);
    out->box = rs_read_rect(msg.ptr + *io_pos + 4u);
    *io_pos += 20u;
    return rs_parse_clip(alloc, msg, io_pos, &out->clip);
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

static proven_err_t rs_parse_qmask(
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_qmask_t *out) {
    memset(out, 0, sizeof(*out));
    if (msg.size - *io_pos < 13u) return PROVEN_ERR_INVALID_FORMAT;
    out->flags = msg.ptr[*io_pos + 0u];
    out->pos_x = rs_get_i32_le(msg.ptr + *io_pos + 1u);
    out->pos_y = rs_get_i32_le(msg.ptr + *io_pos + 5u);
    out->bitmap_off = rs_get_u32_le(msg.ptr + *io_pos + 9u);
    *io_pos += 13u;
    return PROVEN_OK;
}

static void rs_decoded_mask_destroy(rs_display_state_t *st, rs_decoded_mask_t *m) {
    if (m == nullptr) return;
    if (m->owned_buf != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, m->owned_buf);
    }
    memset(m, 0, sizeof(*m));
}

static proven_err_t rs_snapshot_if_aliased(
    rs_display_state_t *st,
    const uint8_t **io_src,
    size_t src_sz,
    const uint8_t *dst_pixels,
    uint8_t **out_snap) {
    *out_snap = nullptr;
    if (*io_src == nullptr || *io_src != dst_pixels || src_sz == 0u) {
        return PROVEN_OK;
    }
    if (!proven_alloc_is_valid(st->alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t copy = st->alloc.alloc_fn(st->alloc.ctx, src_sz, 16u);
    if (!proven_is_ok(copy.err)) return copy.err;
    memcpy(copy.value.ptr, *io_src, src_sz);
    *io_src = copy.value.ptr;
    *out_snap = copy.value.ptr;
    return PROVEN_OK;
}

/* A borrowed image (cache entry or surface) dies when a later image of the same message replaces
 * or evicts the cache entry: copy it before decoding that one. */
static proven_err_t rs_snapshot(
    rs_display_state_t *st,
    const uint8_t **io_src,
    size_t src_sz,
    uint8_t **out_snap) {
    return rs_snapshot_if_aliased(st, io_src, src_sz, *io_src, out_snap);
}

static proven_err_t rs_decode_qmask(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    const rs_qmask_t *qm,
    rs_decoded_mask_t *out) {
    memset(out, 0, sizeof(*out));
    if (qm == nullptr || qm->bitmap_off == 0u) {
        return PROVEN_OK;
    }
    uint8_t *mpx = nullptr;
    size_t msz = 0u;
    uint32_t mw = 0u, mh = 0u;
    bool owned = false;
    bool has_alpha = false;
    proven_err_t err = rs_decode_spice_image(
        st, msg, qm->bitmap_off, &mpx, &msz, &mw, &mh, &owned, &has_alpha);
    (void)has_alpha;
    if (!proven_is_ok(err)) {
        return err;
    }
    const uint8_t *mview = mpx;
    if (!owned) {
        uint8_t *snap = nullptr;
        err = rs_snapshot(st, &mview, msz, &snap);
        if (!proven_is_ok(err)) return err;
        out->owned_buf = snap;
    } else {
        out->owned_buf = mpx;
    }
    out->active = true;
    out->invers = (qm->flags & RS_SPICE_MASK_FLAG_INVERS) != 0u;
    out->pos_x = qm->pos_x;
    out->pos_y = qm->pos_y;
    out->pixels = mview;
    out->w = mw;
    out->h = mh;
    return PROVEN_OK;
}

static inline bool rs_mask_allows(
    const rs_decoded_mask_t *m,
    rs_spice_rect_t box,
    int32_t x,
    int32_t y) {
    if (m == nullptr || !m->active || m->pixels == nullptr) return true;
    int64_t mx = ((int64_t)x - (int64_t)box.left) + (int64_t)m->pos_x;
    int64_t my = ((int64_t)y - (int64_t)box.top) + (int64_t)m->pos_y;
    if (mx < 0 || my < 0 || mx >= (int64_t)m->w || my >= (int64_t)m->h) {
        return false;
    }
    uint32_t px = rs_get_u32_le(m->pixels + ((size_t)my * (size_t)m->w + (size_t)mx) * 4u);
    bool bit = ((px & 0x00ffffffu) != 0u);
    return m->invers ? !bit : bit;
}

static uint32_t rs_apply_rop_px(
    uint32_t dst_px,
    uint32_t src_px,
    uint16_t rop,
    bool src_is_brush) {
    uint16_t inv_flag = src_is_brush ? RS_SPICE_ROPD_INVERS_BRUSH : RS_SPICE_ROPD_INVERS_SRC;
    uint32_t s = ((rop & inv_flag) != 0u) ? (~src_px) : src_px;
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

static uint32_t rs_apply_opaque_rop_px(uint32_t src_px, uint32_t brush_px, uint16_t rop) {
    uint32_t s = ((rop & RS_SPICE_ROPD_INVERS_SRC) != 0u) ? (~src_px) : src_px;
    uint32_t b = ((rop & RS_SPICE_ROPD_INVERS_BRUSH) != 0u) ? (~brush_px) : brush_px;
    uint32_t res = s;

    if ((rop & RS_SPICE_ROPD_OP_BLACKNESS) != 0u) {
        res = 0x00000000u;
    } else if ((rop & RS_SPICE_ROPD_OP_WHITENESS) != 0u) {
        res = 0x00ffffffu;
    } else if ((rop & RS_SPICE_ROPD_OP_INVERS) != 0u) {
        res = ~b;
    } else if ((rop & RS_SPICE_ROPD_OP_OR) != 0u) {
        res = s | b;
    } else if ((rop & RS_SPICE_ROPD_OP_AND) != 0u) {
        res = s & b;
    } else if ((rop & RS_SPICE_ROPD_OP_XOR) != 0u) {
        res = s ^ b;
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
    const rs_decoded_mask_t *mask,
    uint32_t color,
    uint16_t rop,
    bool src_is_brush) {
    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t base_r = rs_intersect_rect(box, surf_r);
    if (base_r.left >= base_r.right || base_r.top >= base_r.bottom) return;

    const rs_spice_rect_t *crects = rs_clip_rects(clip);
    size_t n_clips = (clip != nullptr && clip->has_clip) ? clip->count : 1u;
    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = (clip != nullptr && clip->has_clip)
            ? rs_intersect_rect(base_r, crects[ci])
            : base_r;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;

        for (int32_t y = cr.top; y < cr.bottom; ++y) {
            uint8_t *row = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
            for (int32_t x = cr.left; x < cr.right; ++x) {
                if (!rs_mask_allows(mask, box, x, y)) continue;
                uint8_t *pxp = row + (size_t)x * 4u;
                uint32_t dpx = rs_get_u32_le(pxp);
                uint32_t rpx = rs_apply_rop_px(dpx, color, rop, src_is_brush);
                rs_put_u32_le(pxp, rpx);
            }
        }
        rs_mark_dirty(st, dst, cr);
    }
}

static uint32_t rs_opaque_bits(void) {
    static const uint8_t k_alpha[4] = { 0u, 0u, 0u, 0xffu };
    uint32_t a = 0u;
    memcpy(&a, k_alpha, sizeof(a));
    return a;
}

static void rs_copy_row_opaque(uint8_t *restrict d, const uint8_t *restrict s, size_t px) {
    const uint32_t a = rs_opaque_bits();
    while (px >= 8u) {                    /* fixed-size blocks: compiled to SIMD at -O2 */
        uint32_t v[8];
        memcpy(v, s, sizeof(v));
        for (size_t i = 0u; i < 8u; ++i) v[i] |= a;
        memcpy(d, v, sizeof(v));
        d += sizeof(v);
        s += sizeof(v);
        px -= 8u;
    }
    for (; px > 0u; --px, d += 4u, s += 4u) {
        uint32_t v = 0u;
        memcpy(&v, s, sizeof(v));
        v |= a;
        memcpy(d, &v, sizeof(v));
    }
}

void rs_blit_put(
    rs_display_state_t *st,
    rs_surface_t *dst,
    rs_spice_rect_t box,
    const rs_clip_list_t *clip,
    const uint8_t *src_bgra,
    uint32_t src_w,
    uint32_t src_h,
    rs_spice_rect_t src_area,
    bool bottom_up) {
    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t base_r = rs_intersect_rect(box, surf_r);
    if (base_r.left >= base_r.right || base_r.top >= base_r.bottom) return;
    int64_t box_w = (int64_t)box.right - (int64_t)box.left;
    int64_t box_h = (int64_t)box.bottom - (int64_t)box.top;
    int64_t sa_w = (int64_t)src_area.right - (int64_t)src_area.left;
    int64_t sa_h = (int64_t)src_area.bottom - (int64_t)src_area.top;
    if (box_w <= 0 || box_h <= 0 || sa_w <= 0 || sa_h <= 0) return;

    const uint32_t opaque = rs_opaque_bits();
    const rs_spice_rect_t *crects = rs_clip_rects(clip);
    size_t n_clips = (clip != nullptr && clip->has_clip) ? clip->count : 1u;
    for (size_t ci = 0u; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = (clip != nullptr && clip->has_clip)
            ? rs_intersect_rect(base_r, crects[ci])
            : base_r;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;

        /* Unscaled columns: the part of the row whose source lies inside the image */
        int64_t x_shift = (int64_t)src_area.left - (int64_t)box.left;
        int64_t x0 = cr.left;
        int64_t x1 = cr.right;
        if (x0 + x_shift < 0) x0 = -x_shift;
        if (x1 + x_shift > (int64_t)src_w) x1 = (int64_t)src_w - x_shift;

        for (int32_t y = cr.top; y < cr.bottom; ++y) {
            uint64_t dy = (uint64_t)((int64_t)y - (int64_t)box.top);
            int64_t sy = (int64_t)src_area.top + (int64_t)((dy * (uint64_t)sa_h) / (uint64_t)box_h);
            if (sy < 0 || sy >= (int64_t)src_h) continue;
            if (bottom_up) sy = (int64_t)src_h - 1 - sy;
            uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
            const uint8_t *srow = src_bgra + (size_t)sy * (size_t)src_w * 4u;

            if (box_w == sa_w) {
                if (x0 < x1) {
                    rs_copy_row_opaque(drow + (size_t)x0 * 4u, srow + (size_t)(x0 + x_shift) * 4u,
                                       (size_t)(x1 - x0));
                }
                continue;
            }
            /* Scaled: sx = left + dx * sa_w / box_w, stepped without a division per pixel */
            uint64_t num = (uint64_t)((int64_t)cr.left - (int64_t)box.left) * (uint64_t)sa_w;
            int64_t sx = (int64_t)src_area.left + (int64_t)(num / (uint64_t)box_w);
            int64_t rem = (int64_t)(num % (uint64_t)box_w);
            int64_t step = sa_w / box_w;
            int64_t step_rem = sa_w % box_w;
            for (int32_t x = cr.left; x < cr.right; ++x) {
                if (sx >= (int64_t)src_w) break;
                if (sx >= 0) {
                    uint32_t v = 0u;
                    memcpy(&v, srow + (size_t)sx * 4u, sizeof(v));
                    v |= opaque;
                    memcpy(drow + (size_t)x * 4u, &v, sizeof(v));
                }
                rem += step_rem;
                int64_t carry = (rem >= box_w) ? 1 : 0;   /* no branch: it alternates too often to predict */
                rem -= carry * box_w;
                sx += step + carry;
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
    const rs_decoded_mask_t *mask,
    const uint8_t *src_bgra,
    uint32_t src_w,
    uint32_t src_h,
    rs_spice_rect_t src_area,
    uint16_t rop,
    bool alpha_blend,
    bool src_has_alpha,
    bool dest_has_alpha,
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

    size_t src_total_bytes = 0u;
    if (PROVEN_CKD_MUL(&src_total_bytes, (size_t)src_w, (size_t)src_h) ||
        PROVEN_CKD_MUL(&src_total_bytes, src_total_bytes, 4u)) {
        return;
    }
    const uint8_t *src_view = src_bgra;
    uint8_t *snap = nullptr;
    if (!proven_is_ok(rs_snapshot_if_aliased(st, &src_view, src_total_bytes, dst->pixels, &snap))) {
        return;
    }

    if (rop == RS_SPICE_ROPD_OP_PUT && !alpha_blend && !has_colorkey && (mask == nullptr || !mask->active)) {
        rs_blit_put(st, dst, box, clip, src_view, src_w, src_h, src_area, false);
        if (snap != nullptr) st->alloc.free_fn(st->alloc.ctx, snap);
        return;
    }

    uint32_t key_rgb = transparent_rgb & 0x00ffffffu;
    const rs_spice_rect_t *crects = rs_clip_rects(clip);
    size_t n_clips = (clip != nullptr && clip->has_clip) ? clip->count : 1u;
    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = (clip != nullptr && clip->has_clip)
            ? rs_intersect_rect(base_r, crects[ci])
            : base_r;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;

        for (int32_t y = cr.top; y < cr.bottom; ++y) {
            int64_t dy = (int64_t)y - (int64_t)box.top;
            if (dy < 0) continue;
            int64_t sy = (int64_t)src_area.top + (int64_t)(((uint64_t)dy * (uint64_t)sa_h) / (uint64_t)box_h);
            if (sy < 0 || sy >= (int64_t)src_h) continue;
            uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
            const uint8_t *srow = src_view + (size_t)sy * (size_t)src_w * 4u;

            for (int32_t x = cr.left; x < cr.right; ++x) {
                if (!rs_mask_allows(mask, box, x, y)) continue;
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
                    if (src_has_alpha) {
                        uint32_t eff_a = ((uint32_t)sp[3] * (uint32_t)global_alpha) / 255u;
                        uint32_t inv = 255u - eff_a;
                        for (size_t ch = 0u; ch < 3u; ++ch) {
                            uint32_t sc = ((uint32_t)sp[ch] * (uint32_t)global_alpha) / 255u;
                            uint32_t dc = ((uint32_t)dp[ch] * inv) / 255u;
                            uint32_t sum = sc + dc;
                            dp[ch] = (uint8_t)(sum > 255u ? 255u : sum);
                        }
                        if (dest_has_alpha) {
                            uint32_t oa = eff_a + ((uint32_t)dp[3] * inv) / 255u;
                            dp[3] = (uint8_t)(oa > 255u ? 255u : oa);
                        } else {
                            dp[3] = 0xffu;
                        }
                    } else {
                        uint32_t a = (uint32_t)global_alpha;
                        uint32_t inv = 255u - a;
                        for (size_t ch = 0u; ch < 3u; ++ch) {
                            dp[ch] = (uint8_t)(((uint32_t)sp[ch] * a + (uint32_t)dp[ch] * inv) / 255u);
                        }
                        if (dest_has_alpha) {
                            uint32_t oa = a + ((uint32_t)dp[3] * inv) / 255u;
                            dp[3] = (uint8_t)(oa > 255u ? 255u : oa);
                        } else {
                            dp[3] = 0xffu;
                        }
                    }
                } else if (rop == RS_SPICE_ROPD_OP_PUT) {
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 0xffu;
                } else {
                    uint32_t dpx = rs_get_u32_le(dp);
                    uint32_t spx = rs_get_u32_le(sp);
                    rs_put_u32_le(dp, rs_apply_rop_px(dpx, spx, rop, false));
                }
            }
        }
        rs_mark_dirty(st, dst, cr);
    }

    if (snap != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, snap);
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
    bool *out_owned,
    bool *out_has_alpha) {
    *out_pixels = nullptr;
    *out_size = 0;
    *out_w = 0;
    *out_h = 0;
    *out_owned = false;
    if (out_has_alpha != nullptr) *out_has_alpha = false;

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
        if (out_has_alpha != nullptr) *out_has_alpha = ent->has_alpha;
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
        if (out_has_alpha != nullptr) {
            *out_has_alpha = (s->format == RS_SPICE_SURFACE_FMT_32_ARGB);
        }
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
    memset(mem.value.ptr, 0, px_bytes);

    bool has_alpha = false;
    switch (img_type) {
    case RS_SPICE_IMAGE_TYPE_BITMAP:
        ++st->stats.img_bitmap;
        err = rs_decode_bitmap_ex(
            st->alloc, msg, payload_off, w, h, &st->pal_cache,
            mem.value.ptr, px_bytes, &has_alpha);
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
        err = rs_decode_quic_ex(
            st->alloc,
            (proven_mem_view_t){ .ptr = msg.ptr + payload_off + 4u, .size = qsize },
            w, h, mem.value.ptr, px_bytes, &has_alpha);
        break;
    }
    case RS_SPICE_IMAGE_TYPE_LZ_RGB:
    case RS_SPICE_IMAGE_TYPE_LZ_PLT:
        ++st->stats.img_lz;
        err = rs_decode_lz_ex(
            st->alloc, img_type, img_id, msg, payload_off, w, h,
            nullptr, &st->pal_cache, mem.value.ptr, px_bytes, &has_alpha);
        break;
    case RS_SPICE_IMAGE_TYPE_GLZ_RGB:
    case RS_SPICE_IMAGE_TYPE_ZLIB_GLZ_RGB:
        ++st->stats.img_glz;
        err = rs_decode_lz_ex(
            st->alloc, img_type, img_id, msg, payload_off, w, h,
            &st->glz_dict, &st->pal_cache, mem.value.ptr, px_bytes, &has_alpha);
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
        err = rs_decode_lz4_ex(
            st->alloc,
            (proven_mem_view_t){ .ptr = msg.ptr + payload_off + 4u, .size = dsize },
            w, h, mem.value.ptr, px_bytes, &has_alpha);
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
            if (msg.size - joff < (size_t)data_size || data_size <= jsize) {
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
            has_alpha = true;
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
        rs_cache_put(st, img_id, w, h, mem.value.ptr, px_bytes, has_alpha);
    }

    *out_pixels = mem.value.ptr;
    *out_size = px_bytes;
    *out_w = w;
    *out_h = h;
    *out_owned = true;
    if (out_has_alpha != nullptr) *out_has_alpha = has_alpha;
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_copy_like(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    bool has_brush) {
    (void)has_brush;
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }

    if (msg.size - pos < 20u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos);
    pos += 4u;
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos);
    pos += 16u;

    if (msg.size - pos < 3u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint16_t rop = rs_get_u16_le(msg.ptr + pos);
    pos += 3u; /* rop_descriptor(2) + scale_mode(1) */

    rs_qmask_t qmask;
    err = rs_parse_qmask(msg, &pos, &qmask);
    if (!proven_is_ok(err) || src_bitmap_off == 0u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }

    rs_decoded_mask_t mask = { 0 };
    err = rs_decode_qmask(st, msg, &qmask, &mask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned, nullptr);
    if (!proven_is_ok(err)) {
        rs_decoded_mask_destroy(st, &mask);
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    rs_blit_clipped(
        st, dst, base.box, &base.clip, &mask, src_px, sw, sh, src_area, rop,
        false, false, false, 255u, false, 0u);
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    rs_decoded_mask_destroy(st, &mask);
    rs_clip_list_destroy(st->alloc, &base.clip);
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_opaque(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0u;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }

    if (msg.size - pos < 20u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos);
    pos += 4u;
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos);
    pos += 16u;

    rs_brush_t brush;
    err = rs_parse_brush(msg, &pos, &brush);
    if (!proven_is_ok(err) || msg.size - pos < 3u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint16_t rop = rs_get_u16_le(msg.ptr + pos);
    pos += 3u; /* rop_descriptor(2) + scale_mode(1) */

    rs_qmask_t qmask;
    err = rs_parse_qmask(msg, &pos, &qmask);
    if (!proven_is_ok(err) || src_bitmap_off == 0u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }

    rs_decoded_mask_t mask = { 0 };
    err = rs_decode_qmask(st, msg, &qmask, &mask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    uint8_t *src_px = nullptr;
    size_t src_sz = 0u;
    uint32_t sw = 0u, sh = 0u;
    bool src_owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &src_owned, nullptr);
    if (!proven_is_ok(err)) {
        rs_decoded_mask_destroy(st, &mask);
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    if (!src_owned && brush.type == RS_SPICE_BRUSH_PATTERN && brush.pat_off != 0u) {
        const uint8_t *src_borrowed = src_px;
        uint8_t *src_copy = nullptr;
        err = rs_snapshot(st, &src_borrowed, src_sz, &src_copy);
        if (!proven_is_ok(err)) {
            rs_decoded_mask_destroy(st, &mask);
            rs_clip_list_destroy(st->alloc, &base.clip);
            return err;
        }
        if (src_copy != nullptr) {
            src_px = src_copy;
            src_owned = true;
        }
    }

    uint8_t *pat_px = nullptr;
    size_t pat_sz = 0u;
    uint32_t pw = 0u, ph = 0u;
    bool pat_owned = false;
    if (brush.type == RS_SPICE_BRUSH_PATTERN && brush.pat_off != 0u) {
        err = rs_decode_spice_image(st, msg, brush.pat_off, &pat_px, &pat_sz, &pw, &ph, &pat_owned, nullptr);
        if (!proven_is_ok(err)) {
            if (src_owned && src_px != nullptr) st->alloc.free_fn(st->alloc.ctx, src_px);
            rs_decoded_mask_destroy(st, &mask);
            rs_clip_list_destroy(st->alloc, &base.clip);
            if (err == PROVEN_ERR_UNSUPPORTED) {
                ++st->stats.unhandled_msgs;
                return PROVEN_OK;
            }
            return err;
        }
    }

    const uint8_t *src_view = src_px;
    const uint8_t *pat_view = pat_px;
    uint8_t *src_snap = nullptr;
    uint8_t *pat_snap = nullptr;
    err = rs_snapshot_if_aliased(st, &src_view, src_sz, dst->pixels, &src_snap);
    if (proven_is_ok(err)) {
        err = rs_snapshot_if_aliased(st, &pat_view, pat_sz, dst->pixels, &pat_snap);
    }

    int64_t box_w = (int64_t)base.box.right - (int64_t)base.box.left;
    int64_t box_h = (int64_t)base.box.bottom - (int64_t)base.box.top;
    int64_t sa_w = (int64_t)src_area.right - (int64_t)src_area.left;
    int64_t sa_h = (int64_t)src_area.bottom - (int64_t)src_area.top;
    if (proven_is_ok(err) && box_w > 0 && box_h > 0 && sa_w > 0 && sa_h > 0 && sw > 0u && sh > 0u) {
        rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
        rs_spice_rect_t base_r = rs_intersect_rect(base.box, surf_r);
        const rs_spice_rect_t *crects = rs_clip_rects(&base.clip);
        size_t n_clips = base.clip.has_clip ? base.clip.count : 1u;
        for (size_t ci = 0u; ci < n_clips; ++ci) {
            rs_spice_rect_t cr = base.clip.has_clip ? rs_intersect_rect(base_r, crects[ci]) : base_r;
            if (cr.left >= cr.right || cr.top >= cr.bottom) continue;
            for (int32_t y = cr.top; y < cr.bottom; ++y) {
                int64_t dy = (int64_t)y - (int64_t)base.box.top;
                if (dy < 0) continue;
                int64_t sy = (int64_t)src_area.top + (int64_t)(((uint64_t)dy * (uint64_t)sa_h) / (uint64_t)box_h);
                if (sy < 0 || sy >= (int64_t)sh) continue;
                uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
                const uint8_t *srow = src_view + (size_t)sy * (size_t)sw * 4u;

                const uint8_t *prow = nullptr;
                if (pat_view != nullptr && pw > 0u && ph > 0u) {
                    int64_t py_s = ((int64_t)y - (int64_t)brush.pat_y) % (int64_t)ph;
                    if (py_s < 0) py_s += (int64_t)ph;
                    prow = pat_view + (size_t)(uint32_t)py_s * (size_t)pw * 4u;
                }

                for (int32_t x = cr.left; x < cr.right; ++x) {
                    if (!rs_mask_allows(&mask, base.box, x, y)) continue;
                    int64_t dx = (int64_t)x - (int64_t)base.box.left;
                    if (dx < 0) continue;
                    int64_t sx = (int64_t)src_area.left + (int64_t)(((uint64_t)dx * (uint64_t)sa_w) / (uint64_t)box_w);
                    if (sx < 0 || sx >= (int64_t)sw) continue;
                    uint32_t spx = rs_get_u32_le(srow + (size_t)sx * 4u);
                    uint32_t bpx = 0u;
                    if (brush.type == RS_SPICE_BRUSH_SOLID) {
                        bpx = brush.color;
                    } else if (prow != nullptr) {
                        int64_t px_s = ((int64_t)x - (int64_t)brush.pat_x) % (int64_t)pw;
                        if (px_s < 0) px_s += (int64_t)pw;
                        bpx = rs_get_u32_le(prow + (size_t)(uint32_t)px_s * 4u);
                    }
                    rs_put_u32_le(drow + (size_t)x * 4u, rs_apply_opaque_rop_px(spx, bpx, rop));
                }
            }
            rs_mark_dirty(st, dst, cr);
        }
    }

    if (pat_snap != nullptr) st->alloc.free_fn(st->alloc.ctx, pat_snap);
    if (src_snap != nullptr) st->alloc.free_fn(st->alloc.ctx, src_snap);
    if (pat_owned && pat_px != nullptr) st->alloc.free_fn(st->alloc.ctx, pat_px);
    if (src_owned && src_px != nullptr) st->alloc.free_fn(st->alloc.ctx, src_px);
    rs_decoded_mask_destroy(st, &mask);
    rs_clip_list_destroy(st->alloc, &base.clip);
    return err;
}

proven_err_t rs_handle_draw_alpha_blend(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }

    if (msg.size - pos < 22u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint8_t alpha_flags = msg.ptr[pos];
    uint8_t alpha = msg.ptr[pos + 1u];
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos + 2u);
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos + 6u);
    if (src_bitmap_off == 0u || (size_t)src_bitmap_off + 18u > msg.size) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint8_t img_type = msg.ptr[(size_t)src_bitmap_off + 8u];
    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    bool img_has_alpha = false;
    err = rs_decode_spice_image(
        st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned, &img_has_alpha);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    if (alpha > 0u) {
        bool src_has_alpha = (img_type == RS_SPICE_IMAGE_TYPE_SURFACE)
            ? ((alpha_flags & RS_SPICE_ALPHA_FLAG_SRC_SURFACE_HAS_ALPHA) != 0u)
            : img_has_alpha;
        bool dest_has_alpha = (alpha_flags & RS_SPICE_ALPHA_FLAG_DEST_HAS_ALPHA) != 0u &&
                              (dst->format == RS_SPICE_SURFACE_FMT_32_ARGB);
        rs_blit_clipped(
            st, dst, base.box, &base.clip, nullptr, src_px, sw, sh, src_area, 0u,
            true, src_has_alpha, dest_has_alpha, alpha, false, 0u);
    }
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    rs_clip_list_destroy(st->alloc, &base.clip);
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_transparent(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }

    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }

    /* src_bitmap(4) + src_area(16) + src_color(4) + true_color(4) = 28 bytes */
    if (msg.size - pos < 28u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t src_bitmap_off = rs_get_u32_le(msg.ptr + pos);
    rs_spice_rect_t src_area = rs_read_rect(msg.ptr + pos + 4u);
    uint32_t true_color = rs_get_u32_le(msg.ptr + pos + 24u);
    if (src_bitmap_off == 0u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint8_t *src_px = nullptr;
    size_t src_sz = 0;
    uint32_t sw = 0, sh = 0;
    bool owned = false;
    err = rs_decode_spice_image(st, msg, src_bitmap_off, &src_px, &src_sz, &sw, &sh, &owned, nullptr);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    rs_blit_clipped(
        st, dst, base.box, &base.clip, nullptr, src_px, sw, sh, src_area,
        RS_SPICE_ROPD_OP_PUT, false, false, false, 255u, true, true_color);
    if (owned && src_px != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, src_px);
    }
    rs_clip_list_destroy(st->alloc, &base.clip);
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_fill(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }
    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }

    rs_brush_t brush;
    err = rs_parse_brush(msg, &pos, &brush);
    if (!proven_is_ok(err) || msg.size - pos < 2u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint16_t rop = rs_get_u16_le(msg.ptr + pos);
    pos += 2u;

    rs_qmask_t qmask;
    err = rs_parse_qmask(msg, &pos, &qmask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }

    rs_decoded_mask_t mask = { 0 };
    err = rs_decode_qmask(st, msg, &qmask, &mask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }

    if (brush.type == RS_SPICE_BRUSH_SOLID || brush.type == RS_SPICE_BRUSH_NONE) {
        uint32_t col = (brush.type == RS_SPICE_BRUSH_SOLID) ? brush.color : 0u;
        rs_fill_rect_clipped(st, dst, base.box, &base.clip, &mask, col, rop, true);
    } else if (brush.type == RS_SPICE_BRUSH_PATTERN && brush.pat_off != 0u) {
        uint8_t *pat_px = nullptr;
        size_t pat_sz = 0;
        uint32_t pw = 0, ph = 0;
        bool owned = false;
        err = rs_decode_spice_image(st, msg, brush.pat_off, &pat_px, &pat_sz, &pw, &ph, &owned, nullptr);
        if (!proven_is_ok(err)) {
            rs_decoded_mask_destroy(st, &mask);
            rs_clip_list_destroy(st->alloc, &base.clip);
            if (err == PROVEN_ERR_UNSUPPORTED) {
                ++st->stats.unhandled_msgs;
                return PROVEN_OK;
            }
            return err;
        }
        const uint8_t *pat_view = pat_px;
        uint8_t *pat_snap = nullptr;
        err = rs_snapshot_if_aliased(st, &pat_view, pat_sz, dst->pixels, &pat_snap);
        if (proven_is_ok(err) && pw > 0 && ph > 0) {
            rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
            rs_spice_rect_t base_r = rs_intersect_rect(base.box, surf_r);
            const rs_spice_rect_t *crects = rs_clip_rects(&base.clip);
            size_t n_clips = base.clip.has_clip ? base.clip.count : 1u;
            for (size_t ci = 0; ci < n_clips; ++ci) {
                rs_spice_rect_t cr = base.clip.has_clip
                    ? rs_intersect_rect(base_r, crects[ci])
                    : base_r;
                if (cr.left >= cr.right || cr.top >= cr.bottom) continue;
                for (int32_t y = cr.top; y < cr.bottom; ++y) {
                    int64_t py_s = ((int64_t)y - (int64_t)brush.pat_y) % (int64_t)ph;
                    if (py_s < 0) py_s += (int64_t)ph;
                    uint32_t py = (uint32_t)py_s;
                    uint8_t *drow = dst->pixels + (size_t)y * (size_t)dst->width * 4u;
                    const uint8_t *prow = pat_view + (size_t)py * (size_t)pw * 4u;
                    for (int32_t x = cr.left; x < cr.right; ++x) {
                        if (!rs_mask_allows(&mask, base.box, x, y)) continue;
                        int64_t px_s = ((int64_t)x - (int64_t)brush.pat_x) % (int64_t)pw;
                        if (px_s < 0) px_s += (int64_t)pw;
                        uint32_t px = (uint32_t)px_s;
                        uint32_t c = rs_get_u32_le(prow + (size_t)px * 4u);
                        uint32_t d = rs_get_u32_le(drow + (size_t)x * 4u);
                        rs_put_u32_le(drow + (size_t)x * 4u, rs_apply_rop_px(d, c, rop, true));
                    }
                }
                rs_mark_dirty(st, dst, cr);
            }
        }
        if (pat_snap != nullptr) st->alloc.free_fn(st->alloc.ctx, pat_snap);
        if (owned && pat_px != nullptr) st->alloc.free_fn(st->alloc.ctx, pat_px);
        if (!proven_is_ok(err)) {
            rs_decoded_mask_destroy(st, &mask);
            rs_clip_list_destroy(st->alloc, &base.clip);
            return err;
        }
    }
    rs_decoded_mask_destroy(st, &mask);
    rs_clip_list_destroy(st->alloc, &base.clip);
    ++st->stats.draw_fill;
    return PROVEN_OK;
}

proven_err_t rs_handle_draw_rop_only(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    uint16_t msg_type) {
    size_t pos = 0u;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }
    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }
    rs_qmask_t qmask;
    err = rs_parse_qmask(msg, &pos, &qmask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }
    rs_decoded_mask_t mask = { 0 };
    err = rs_decode_qmask(st, msg, &qmask, &mask);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        if (err == PROVEN_ERR_UNSUPPORTED) {
            ++st->stats.unhandled_msgs;
            return PROVEN_OK;
        }
        return err;
    }
    uint16_t rop = RS_SPICE_ROPD_OP_BLACKNESS;
    if (msg_type == RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS) rop = RS_SPICE_ROPD_OP_WHITENESS;
    if (msg_type == RS_SPICE_MSG_DISPLAY_DRAW_INVERS) rop = RS_SPICE_ROPD_OP_INVERS;
    rs_fill_rect_clipped(st, dst, base.box, &base.clip, &mask, 0u, rop, false);
    rs_decoded_mask_destroy(st, &mask);
    rs_clip_list_destroy(st->alloc, &base.clip);
    return PROVEN_OK;
}

proven_err_t rs_handle_copy_bits(rs_display_state_t *st, proven_mem_view_t msg) {
    size_t pos = 0;
    rs_display_base_t base;
    proven_err_t err = rs_parse_display_base(st->alloc, msg, &pos, &base);
    if (!proven_is_ok(err)) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return err;
    }
    rs_surface_t *dst = rs_find_surface_mut(st, base.surface_id);
    if (dst == nullptr) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_NOT_FOUND;
    }
    if (msg.size - pos < 8u) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_ERR_INVALID_FORMAT;
    }

    int32_t src_x = rs_get_i32_le(msg.ptr + pos);
    int32_t src_y = rs_get_i32_le(msg.ptr + pos + 4u);

    rs_spice_rect_t surf_r = { 0, 0, (int32_t)dst->height, (int32_t)dst->width };
    rs_spice_rect_t r = rs_intersect_rect(base.box, surf_r);
    if (r.left >= r.right || r.top >= r.bottom) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_OK;
    }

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
    if (dl >= dr || dt >= db) {
        rs_clip_list_destroy(st->alloc, &base.clip);
        return PROVEN_OK;
    }

    rs_spice_rect_t clamped = { (int32_t)dt, (int32_t)dl, (int32_t)db, (int32_t)dr };
    size_t stride = (size_t)dst->width * 4u;
    bool top_to_bottom = (dy <= 0);
    const rs_spice_rect_t *crects = rs_clip_rects(&base.clip);
    size_t n_clips = base.clip.has_clip ? base.clip.count : 1u;

    /* Snapshot source surface when multiple clip rects could overwrite shifted source pixels */
    const uint8_t *src_base = dst->pixels;
    uint8_t *snap = nullptr;
    if (base.clip.has_clip && n_clips > 1u && (dx != 0 || dy != 0) && dst->pixels_size > 0u) {
        err = rs_snapshot_if_aliased(st, &src_base, dst->pixels_size, dst->pixels, &snap);
        if (!proven_is_ok(err)) {
            rs_clip_list_destroy(st->alloc, &base.clip);
            return err;
        }
    }

    for (size_t ci = 0; ci < n_clips; ++ci) {
        rs_spice_rect_t cr = base.clip.has_clip
            ? rs_intersect_rect(clamped, crects[ci])
            : clamped;
        if (cr.left >= cr.right || cr.top >= cr.bottom) continue;
        size_t w = (size_t)((int64_t)cr.right - (int64_t)cr.left);
        size_t row_bytes = w * 4u;
        int64_t ch = (int64_t)cr.bottom - (int64_t)cr.top;
        for (int64_t i = 0; i < ch; ++i) {
            int64_t y = top_to_bottom ? ((int64_t)cr.top + i) : ((int64_t)cr.bottom - 1 - i);
            int64_t sy = y - dy;
            uint8_t *dp = dst->pixels + (size_t)y * stride + (size_t)cr.left * 4u;
            const uint8_t *sp = src_base + (size_t)sy * stride + (size_t)(cr.left - dx) * 4u;
            memmove(dp, sp, row_bytes);
        }
        rs_mark_dirty(st, dst, cr);
    }

    if (snap != nullptr) st->alloc.free_fn(st->alloc.ctx, snap);
    rs_clip_list_destroy(st->alloc, &base.clip);
    ++st->stats.copy_bits;
    return PROVEN_OK;
}
