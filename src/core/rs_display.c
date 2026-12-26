/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include "rs_core.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <limits.h>
#include <string.h>

static_assert(RS_DISPLAY_GLZ_WINDOW_PIXELS > 0u && RS_DISPLAY_GLZ_WINDOW_PIXELS <= (1u << 25),
              "GLZ window must be in (0, LZ_MAX_WINDOW_SIZE]");
static_assert(RS_DISPLAY_GLZ_DICT_MAX_BYTES >= (size_t)RS_DISPLAY_GLZ_WINDOW_PIXELS * 6u,
              "GLZ dictionary needs at least 1.5x headroom over 4 Bpp window bytes");
static_assert(RS_DISPLAY_DEFAULT_QUOTA >= (size_t)RS_DISPLAY_PIXMAP_CACHE_PIXELS * 4u,
              "Display cache quota must cover advertised pixmap cache pixels");

void rs_mark_dirty(rs_display_state_t *st, const rs_surface_t *dst, rs_spice_rect_t r) {
    if (st == nullptr || r.left >= r.right || r.top >= r.bottom) return;
    if (dst != nullptr) {
        bool is_primary = (dst->id == 0u) || ((dst->flags & RS_SPICE_SURFACE_FLAG_PRIMARY) != 0u);
        bool is_head_surf = false;
        if (!is_primary) {
            for (uint32_t i = 0u; i < st->head_count && i < RS_DISPLAY_MAX_HEADS; ++i) {
                if (st->heads[i].active && st->heads[i].surface_id == dst->id) {
                    is_head_surf = true;
                    break;
                }
            }
            if (!is_head_surf) return;
        }
    }
    if (!st->dirty_valid) {
        st->dirty_valid = true;
        st->dirty_rect = r;
    } else {
        if (r.top < st->dirty_rect.top) st->dirty_rect.top = r.top;
        if (r.left < st->dirty_rect.left) st->dirty_rect.left = r.left;
        if (r.bottom > st->dirty_rect.bottom) st->dirty_rect.bottom = r.bottom;
        if (r.right > st->dirty_rect.right) st->dirty_rect.right = r.right;
    }
}

rs_surface_t *rs_find_surface_mut(rs_display_state_t *st, uint32_t id) {
    if (st == nullptr || st->surfaces == nullptr) return nullptr;
    for (size_t i = 0; i < st->surface_cap; ++i) {
        if (st->surfaces[i].active && st->surfaces[i].id == id) {
            return &st->surfaces[i];
        }
    }
    return nullptr;
}

static void rs_drop_kept(rs_display_state_t *st) {
    if (st->kept_pixels != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, st->kept_pixels);
    }
    st->kept_pixels = nullptr;
    st->kept_size = 0u;
    st->kept_w = st->kept_h = st->kept_fmt = 0u;
}

static void rs_destroy_surface_slot(rs_display_state_t *st, rs_surface_t *s) {
    if (!s->active) return;
    bool was_primary = (s->id == 0u) || ((s->flags & RS_SPICE_SURFACE_FLAG_PRIMARY) != 0u);
    if (s->pixels != nullptr && was_primary && st->ever_drawn && proven_alloc_is_valid(st->alloc)) {
        rs_drop_kept(st);
        st->kept_pixels = s->pixels;
        st->kept_size = s->pixels_size;
        st->kept_w = s->width;
        st->kept_h = s->height;
        st->kept_fmt = s->format;
    } else if (s->pixels != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, s->pixels);
    }
    memset(s, 0, sizeof(*s));
    if (was_primary) {
        ++st->primary_generation;
        st->dirty_valid = false;
        st->marked = false;
        st->primary_draws = 0u;
    }
}

void rs_display_init(
    rs_display_state_t *st,
    proven_allocator_t alloc,
    size_t max_surface_bytes) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
    st->alloc = alloc;
    st->max_surface_bytes = max_surface_bytes > 0 ? max_surface_bytes : RS_DISPLAY_DEFAULT_QUOTA;
    st->cache.max_bytes = RS_DISPLAY_DEFAULT_QUOTA;
    rs_cache_init_buckets(&st->cache);
    rs_palette_cache_init(&st->pal_cache);
    st->stats.last_error_img_type = 0xffu;
    rs_glz_dict_init(&st->glz_dict, RS_DISPLAY_GLZ_DICT_MAX_BYTES);
}

void rs_display_destroy(rs_display_state_t *st) {
    if (st == nullptr) return;
    if (st->stream_destroy_all_fn != nullptr) {
        st->stream_destroy_all_fn(st->cb_ctx);
    }
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
    }
    if (st->surfaces != nullptr) {
        for (size_t i = 0; i < st->surface_cap; ++i) {
            rs_destroy_surface_slot(st, &st->surfaces[i]);
        }
        if (proven_alloc_is_valid(st->alloc)) {
            st->alloc.free_fn(st->alloc.ctx, st->surfaces);
        }
        st->surfaces = nullptr;
        st->surface_cap = 0u;
    }
    rs_drop_kept(st);
    rs_stream_frame_buf_free(st);
    rs_cache_clear(st);
    rs_palette_cache_clear(st->alloc, &st->pal_cache);
    rs_glz_dict_reset(st->alloc, &st->glz_dict);
    memset(st, 0, sizeof(*st));
}

const rs_surface_t *rs_display_primary(const rs_display_state_t *st) {
    if (st == nullptr || st->surfaces == nullptr) return nullptr;
    for (size_t i = 0; i < st->surface_cap; ++i) {
        if (st->surfaces[i].active &&
            (st->surfaces[i].id == 0u ||
             (st->surfaces[i].flags & RS_SPICE_SURFACE_FLAG_PRIMARY) != 0u)) {
            return &st->surfaces[i];
        }
    }
    return nullptr;
}

const rs_surface_t *rs_display_find_surface(
    const rs_display_state_t *st,
    uint32_t surface_id) {
    if (st == nullptr || st->surfaces == nullptr) return nullptr;
    for (size_t i = 0; i < st->surface_cap; ++i) {
        if (st->surfaces[i].active && st->surfaces[i].id == surface_id) {
            return &st->surfaces[i];
        }
    }
    return nullptr;
}

bool rs_display_primary_blank(const rs_display_state_t *st) {
    if (st == nullptr || !st->ever_drawn || st->marked || st->primary_kept || st->primary_draws > 0u) return false;
    const rs_surface_t *prim = rs_display_primary(st);
    return prim != nullptr && prim->pixels != nullptr && prim->width > 0u && prim->height > 0u;
}

rs_head_state_t rs_display_head_state(const rs_display_state_t *st, uint32_t head_idx) {
    if (st == nullptr) return RS_HEAD_NO_SURFACE;
    rs_spice_rect_t r;
    if (rs_display_get_head_rect(st, head_idx, nullptr, &r)) return RS_HEAD_SHOWN;
    const rs_surface_t *prim = rs_display_primary(st);
    if (prim == nullptr || prim->pixels == nullptr || prim->width == 0u || prim->height == 0u) {
        return RS_HEAD_NO_SURFACE;
    }
    if (st->head_count == 0u) return (head_idx == 0u) ? RS_HEAD_CHANGING : RS_HEAD_OFF;
    if (head_idx >= st->head_count || head_idx >= RS_DISPLAY_MAX_HEADS) return RS_HEAD_OFF;
    const rs_display_head_t *h = &st->heads[head_idx];
    if (!h->active || h->width == 0u || h->height == 0u) return RS_HEAD_OFF;
    return RS_HEAD_CHANGING;
}

bool rs_display_get_head_rect(
    const rs_display_state_t *st,
    uint32_t head_idx,
    uint32_t *out_surface_id,
    rs_spice_rect_t *out_rect) {
    if (st == nullptr || out_rect == nullptr) return false;
    if (st->head_count > 0u) {
        if (head_idx >= st->head_count || head_idx >= RS_DISPLAY_MAX_HEADS) return false;
        const rs_display_head_t *h = &st->heads[head_idx];
        if (!h->active || h->width == 0u || h->height == 0u) return false;
        const rs_surface_t *surf = rs_display_find_surface(st, h->surface_id);
        if (surf == nullptr) return false;
        uint64_t rx = (uint64_t)h->x + (uint64_t)h->width;
        uint64_t by = (uint64_t)h->y + (uint64_t)h->height;
        if (rx > (uint64_t)surf->width || by > (uint64_t)surf->height ||
            rx > (uint64_t)INT32_MAX || by > (uint64_t)INT32_MAX) {
            return false;
        }
        if (out_surface_id != nullptr) *out_surface_id = h->surface_id;
        *out_rect = (rs_spice_rect_t){
            .top = (int32_t)h->y,
            .left = (int32_t)h->x,
            .bottom = (int32_t)by,
            .right = (int32_t)rx,
        };
        return true;
    }
    if (head_idx != 0u) return false;
    const rs_surface_t *prim = rs_display_primary(st);
    if (prim == nullptr || prim->width == 0u || prim->height == 0u ||
        prim->width > (uint32_t)INT32_MAX || prim->height > (uint32_t)INT32_MAX) {
        return false;
    }
    if (out_surface_id != nullptr) *out_surface_id = prim->id;
    *out_rect = (rs_spice_rect_t){
        .top = 0,
        .left = 0,
        .bottom = (int32_t)prim->height,
        .right = (int32_t)prim->width,
    };
    return true;
}

void rs_display_clear_dirty(rs_display_state_t *st) {
    if (st == nullptr) return;
    st->dirty_valid = false;
    st->dirty_rect = (rs_spice_rect_t){ 0 };
}

static bool rs_display_ensure_surface_cap(rs_display_state_t *st, size_t min_cap) {
    if (st->surfaces != nullptr && st->surface_cap >= min_cap) return true;
    size_t new_cap = (st->surface_cap == 0u) ? RS_DISPLAY_INIT_SURFACES : (st->surface_cap * 2u);
    if (new_cap < min_cap) new_cap = min_cap;
    if (new_cap > RS_DISPLAY_MAX_SURFACES) new_cap = RS_DISPLAY_MAX_SURFACES;
    if (new_cap <= st->surface_cap && st->surfaces != nullptr) return false;

    size_t bytes = 0u;
    if (PROVEN_CKD_MUL(&bytes, new_cap, sizeof(rs_surface_t))) return false;
    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, bytes, 16u);
    if (!proven_is_ok(mem.err)) return false;
    rs_surface_t *arr = (rs_surface_t *)mem.value.ptr;
    memset(arr, 0, bytes);
    if (st->surfaces != nullptr) {
        memcpy(arr, st->surfaces, st->surface_cap * sizeof(rs_surface_t));
        st->alloc.free_fn(st->alloc.ctx, st->surfaces);
    }
    st->surfaces = arr;
    st->surface_cap = new_cap;
    return true;
}

static proven_err_t rs_handle_surface_create_params(
    rs_display_state_t *st,
    uint32_t sid,
    uint32_t w,
    uint32_t h,
    uint32_t fmt,
    uint32_t flags) {
    if (fmt != RS_SPICE_SURFACE_FMT_32_xRGB &&
        fmt != RS_SPICE_SURFACE_FMT_32_ARGB &&
        fmt != RS_SPICE_SURFACE_FMT_16_555 &&
        fmt != RS_SPICE_SURFACE_FMT_16_565) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (w > (uint32_t)(INT32_MAX / 4) || h > (uint32_t)INT32_MAX) return PROVEN_ERR_OVERFLOW;
    if (!proven_alloc_is_valid(st->alloc)) return PROVEN_ERR_INVALID_ARG;
    rs_surface_spec_t spec = {
        .width = w,
        .height = h,
        .stride = (int32_t)(w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t px_size = 0;
    proven_err_t err = rs_surface_validate(&spec, st->max_surface_bytes, &px_size);
    if (!proven_is_ok(err)) return err;

    if (!rs_display_ensure_surface_cap(st, RS_DISPLAY_INIT_SURFACES)) {
        return PROVEN_ERR_NOMEM;
    }

    rs_surface_t *existing = rs_find_surface_mut(st, sid);
    if (existing != nullptr) {
        rs_destroy_surface_slot(st, existing);
    }

    /* One surface is limited above; all of them together here (the server names up to 512). */
    size_t held = st->kept_pixels != nullptr ? st->kept_size : 0u;
    for (size_t i = 0u; i < st->surface_cap; ++i) {
        if (st->surfaces[i].active) held += st->surfaces[i].pixels_size;
    }
    size_t total = 0u;
    if (PROVEN_CKD_MUL(&total, st->max_surface_bytes, RS_DISPLAY_TOTAL_SURFACES)) total = SIZE_MAX;
    if (held > total - px_size) return PROVEN_ERR_LIMIT;   /* px_size is at most max_surface_bytes */

    rs_surface_t *slot = nullptr;
    for (size_t i = 0; i < st->surface_cap; ++i) {
        if (!st->surfaces[i].active) {
            slot = &st->surfaces[i];
            break;
        }
    }
    if (slot == nullptr) {
        if (st->surface_cap >= RS_DISPLAY_MAX_SURFACES) {
            return PROVEN_ERR_OUT_OF_BOUNDS;
        }
        size_t old_cap = st->surface_cap;
        if (!rs_display_ensure_surface_cap(st, old_cap + 1u)) {
            return PROVEN_ERR_NOMEM;
        }
        slot = &st->surfaces[old_cap];
    }

    bool primary = (sid == 0u || (flags & RS_SPICE_SURFACE_FLAG_PRIMARY) != 0u);
    uint8_t *pixels = nullptr;
    bool kept = false;
    if (primary && st->kept_pixels != nullptr && st->kept_size == px_size &&
        st->kept_w == w && st->kept_h == h && st->kept_fmt == fmt) {
        pixels = st->kept_pixels;                 /* same screen size again: start from the last picture */
        st->kept_pixels = nullptr;
        kept = true;
    } else {
        proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, px_size, 16u);
        if (!proven_is_ok(mem.err)) return mem.err;
        memset(mem.value.ptr, 0, px_size);
        pixels = mem.value.ptr;
    }
    if (primary) rs_drop_kept(st);

    slot->active = true;
    slot->id = sid;
    slot->width = w;
    slot->height = h;
    slot->format = fmt;
    slot->flags = flags;
    slot->pixels = pixels;
    slot->pixels_size = px_size;

    ++st->stats.surface_creates;
    if (sid == 0u || (flags & RS_SPICE_SURFACE_FLAG_PRIMARY) != 0u) {
        ++st->primary_generation;
        st->marked = false;
        st->primary_draws = 0u;
        st->primary_kept = kept;
        if (kept) ++st->primary_keeps;
        rs_mark_dirty(st, slot, (rs_spice_rect_t){ 0, 0, (int32_t)h, (int32_t)w });
    }
    return PROVEN_OK;
}

static proven_err_t rs_handle_surface_create(rs_display_state_t *st, proven_mem_view_t msg) {
    if (msg.size < 20u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t sid = rs_get_u32_le(msg.ptr + 0);
    uint32_t w = rs_get_u32_le(msg.ptr + 4);
    uint32_t h = rs_get_u32_le(msg.ptr + 8);
    uint32_t fmt = rs_get_u32_le(msg.ptr + 12);
    uint32_t flags = rs_get_u32_le(msg.ptr + 16);
    return rs_handle_surface_create_params(st, sid, w, h, fmt, flags);
}

static proven_err_t rs_handle_display_mode(rs_display_state_t *st, proven_mem_view_t msg) {
    if (msg.size < 12u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t w = rs_get_u32_le(msg.ptr + 0);
    uint32_t h = rs_get_u32_le(msg.ptr + 4);
    uint32_t bits = rs_get_u32_le(msg.ptr + 8);
    uint32_t fmt = RS_SPICE_SURFACE_FMT_INVALID;
    if (bits == 16u) {
        fmt = RS_SPICE_SURFACE_FMT_16_565;
    } else if (bits == 24u || bits == 32u) {
        fmt = RS_SPICE_SURFACE_FMT_32_xRGB;
    } else {
        return PROVEN_ERR_UNSUPPORTED;
    }
    return rs_handle_surface_create_params(
        st, 0u, w, h, fmt, RS_SPICE_SURFACE_FLAG_PRIMARY);
}

static proven_err_t rs_display_handle_msg_depth(
    rs_display_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t msg,
    int depth);

static proven_err_t rs_display_list_cb(
    void *ctx,
    uint16_t sub_type,
    proven_mem_view_t sub_body) {
    rs_display_state_t *st = ctx;
    return rs_display_handle_msg_depth(st, sub_type, sub_body, 1);
}

static proven_err_t rs_display_handle_msg_depth(
    rs_display_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t msg,
    int depth) {
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (msg.size > 0 && msg.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    if (depth == 0) {
        st->stats.last_error_img_type = 0xffu;
    }
    ++st->stats.msgs_total;

    proven_err_t err = PROVEN_OK;
    switch (msg_type) {
    case RS_SPICE_MSG_LIST:
        if (depth > 0) return PROVEN_ERR_INVALID_FORMAT;
        err = rs_spice_dispatch_msg_list(msg, rs_display_list_cb, st);
        break;
    case RS_SPICE_MSG_DISPLAY_MODE:
        err = rs_handle_display_mode(st, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_MARK:
        st->marked = true;
        break;
    case RS_SPICE_MSG_DISPLAY_RESET:
        if (st->stream_destroy_all_fn != nullptr) {
            st->stream_destroy_all_fn(st->cb_ctx);
        }
        if (st->surfaces != nullptr) {
            for (size_t i = 0; i < st->surface_cap; ++i) {
                rs_destroy_surface_slot(st, &st->surfaces[i]);
            }
        }
        rs_cache_clear(st);
        rs_palette_cache_clear(st->alloc, &st->pal_cache);
        rs_glz_dict_reset(st->alloc, &st->glz_dict);
        for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
            rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
        }
        memset(st->streams, 0, sizeof(st->streams));
        rs_stream_frame_buf_free(st);
        memset(st->heads, 0, sizeof(st->heads));
        st->head_count = 0u;
        st->max_heads = 0u;
        ++st->heads_generation;
        break;
    case RS_SPICE_MSG_DISPLAY_SURFACE_CREATE:
        err = rs_handle_surface_create(st, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY: {
        if (msg.size < 4u) { err = PROVEN_ERR_INVALID_FORMAT; break; }
        uint32_t sid = rs_get_u32_le(msg.ptr);
        rs_surface_t *s = rs_find_surface_mut(st, sid);
        if (s != nullptr) rs_destroy_surface_slot(st, s);
        break;
    }
    case RS_SPICE_MSG_DISPLAY_INVAL_ALL_PIXMAPS:
        rs_cache_clear(st);
        break;
    case RS_SPICE_MSG_DISPLAY_INVAL_LIST: {
        if (msg.size < 2u) { err = PROVEN_ERR_INVALID_FORMAT; break; }
        uint16_t cnt = rs_get_u16_le(msg.ptr);
        size_t need = 0;
        if (PROVEN_CKD_MUL(&need, (size_t)cnt, 9u) || msg.size - 2u < need) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        for (uint16_t i = 0; i < cnt; ++i) {
            uint8_t rtype = msg.ptr[2u + (size_t)i * 9u];
            uint64_t id = rs_get_u64_le(msg.ptr + 2u + (size_t)i * 9u + 1u);
            if (rtype == 1u) {
                rs_cache_remove(st, id);
            } else if (rtype == 2u) {
                rs_palette_cache_remove(&st->pal_cache, id);
            }
        }
        break;
    }
    case RS_SPICE_MSG_DISPLAY_INVAL_PALETTE: {
        if (msg.size < 8u) { err = PROVEN_ERR_INVALID_FORMAT; break; }
        uint64_t id = rs_get_u64_le(msg.ptr);
        rs_palette_cache_remove(&st->pal_cache, id);
        break;
    }
    case RS_SPICE_MSG_DISPLAY_INVAL_ALL_PALETTES:
        rs_palette_cache_clear(st->alloc, &st->pal_cache);
        break;
    case RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG: {
        if (msg.size < 4u) { err = PROVEN_ERR_INVALID_FORMAT; break; }
        uint16_t count = rs_get_u16_le(msg.ptr + 0u);
        uint16_t max_allowed = rs_get_u16_le(msg.ptr + 2u);
        size_t need = 0u;
        if (PROVEN_CKD_MUL(&need, (size_t)count, 28u) || msg.size - 4u < need) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        memset(st->heads, 0, sizeof(st->heads));
        uint32_t store_n = (count > RS_DISPLAY_MAX_HEADS) ? RS_DISPLAY_MAX_HEADS : (uint32_t)count;
        for (uint32_t i = 0u; i < store_n; ++i) {
            const uint8_t *hp = msg.ptr + 4u + (size_t)i * 28u;
            uint32_t hw = rs_get_u32_le(hp + 8u);
            uint32_t hh = rs_get_u32_le(hp + 12u);
            st->heads[i].id         = rs_get_u32_le(hp + 0u);
            st->heads[i].surface_id = rs_get_u32_le(hp + 4u);
            st->heads[i].width      = hw;
            st->heads[i].height     = hh;
            st->heads[i].x          = rs_get_u32_le(hp + 16u);
            st->heads[i].y          = rs_get_u32_le(hp + 20u);
            st->heads[i].flags      = rs_get_u32_le(hp + 24u);
            st->heads[i].active     = (hw > 0u && hh > 0u);
        }
        st->head_count = store_n;
        uint32_t mh = (max_allowed > RS_DISPLAY_MAX_HEADS) ? RS_DISPLAY_MAX_HEADS : (uint32_t)max_allowed;
        st->max_heads = (mh >= store_n) ? mh : store_n;
        ++st->heads_generation;
        const rs_surface_t *prim = rs_display_primary(st);
        if (prim != nullptr && prim->width <= (uint32_t)INT32_MAX && prim->height <= (uint32_t)INT32_MAX) {
            rs_mark_dirty(st, prim, (rs_spice_rect_t){ 0, 0, (int32_t)prim->height, (int32_t)prim->width });
        } else {
            st->dirty_valid = true;
        }
        break;
    }
    case RS_SPICE_MSG_DISPLAY_DRAW_COPY:
    case RS_SPICE_MSG_DISPLAY_DRAW_OPAQUE:
        err = rs_handle_draw(st, msg_type, msg);
        if (proven_is_ok(err)) ++st->stats.draw_copy;
        break;
    case RS_SPICE_MSG_DISPLAY_DRAW_BLEND:
    case RS_SPICE_MSG_DISPLAY_DRAW_TRANSPARENT:
    case RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND:
    case RS_SPICE_MSG_DISPLAY_DRAW_FILL:
    case RS_SPICE_MSG_DISPLAY_DRAW_BLACKNESS:
    case RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS:
    case RS_SPICE_MSG_DISPLAY_DRAW_INVERS:
    case RS_SPICE_MSG_DISPLAY_COPY_BITS:
        err = rs_handle_draw(st, msg_type, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_CREATE:
        err = rs_handle_stream_create(st, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_DATA:
        err = rs_handle_stream_data(st, msg, false);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_DATA_SIZED:
        err = rs_handle_stream_data(st, msg, true);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_CLIP:
        err = rs_handle_stream_clip(st, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_ACTIVATE_REPORT:
        err = rs_handle_stream_activate_report(st, msg);
        break;
    case RS_SPICE_MSG_DISPLAY_STREAM_DESTROY: {
        if (msg.size < 4u) { err = PROVEN_ERR_INVALID_FORMAT; break; }
        uint32_t id = rs_get_u32_le(msg.ptr);
        for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
            if (st->streams[i].active && st->streams[i].id == id) {
                rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
                memset(&st->streams[i], 0, sizeof(st->streams[i]));
                if (st->stream_destroy_fn != nullptr) {
                    st->stream_destroy_fn(st->cb_ctx, id);
                }
                break;
            }
        }
        bool any = false;
        for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS && !any; ++i) any = st->streams[i].active;
        if (!any) rs_stream_frame_buf_free(st);
        break;
    }
    case RS_SPICE_MSG_DISPLAY_STREAM_DESTROY_ALL:
        for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
            rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
        }
        memset(st->streams, 0, sizeof(st->streams));
        rs_stream_frame_buf_free(st);
        if (st->stream_destroy_all_fn != nullptr) {
            st->stream_destroy_all_fn(st->cb_ctx);
        }
        break;
    default:
        ++st->stats.unhandled_msgs;
        st->stats.last_unhandled_type = msg_type;
        break;
    }

    if (!proven_is_ok(err)) {
        st->stats.last_error_msg_type = msg_type;
        st->stats.last_error = err;
    } else if ((msg_type >= RS_SPICE_MSG_DISPLAY_DRAW_FILL && msg_type <= RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND) ||
               msg_type == RS_SPICE_MSG_DISPLAY_DRAW_COMPOSITE ||
               msg_type == RS_SPICE_MSG_DISPLAY_COPY_BITS ||
               msg_type == RS_SPICE_MSG_DISPLAY_STREAM_DATA ||
               msg_type == RS_SPICE_MSG_DISPLAY_STREAM_DATA_SIZED) {
        ++st->primary_draws;
        st->ever_drawn = true;
    }
    return err;
}

proven_err_t rs_display_handle_msg(
    rs_display_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t msg) {
    return rs_display_handle_msg_depth(st, msg_type, msg, 0);
}
