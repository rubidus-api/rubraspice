/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_d3d11.h"

#include "proven/error.h"

#include <limits.h>
#include <string.h>

static bool rs_paint_surface_slice(
    const rs_surface_t *surf,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest) {
    if (surf == nullptr || surf->pixels == nullptr || hdc == nullptr ||
        surf->width == 0u || surf->height == 0u ||
        surf->width > (uint32_t)(INT32_MAX / 4) || surf->height > (uint32_t)INT32_MAX) {
        return false;
    }
    int64_t dst_w64 = (int64_t)dst_rect.right - (int64_t)dst_rect.left;
    int64_t dst_h64 = (int64_t)dst_rect.bottom - (int64_t)dst_rect.top;
    if (dst_w64 <= 0 || dst_h64 <= 0 || dst_w64 > (int64_t)INT_MAX || dst_h64 > (int64_t)INT_MAX) {
        return false;
    }

    int64_t sl = (int64_t)src_rect.left;
    int64_t st = (int64_t)src_rect.top;
    int64_t sr = (int64_t)src_rect.right;
    int64_t sb = (int64_t)src_rect.bottom;
    if (sr <= sl || sb <= st) {
        sl = 0;
        st = 0;
        sr = (int64_t)surf->width;
        sb = (int64_t)surf->height;
    }
    if (sl < 0) sl = 0;
    if (st < 0) st = 0;
    if (sr > (int64_t)surf->width) sr = (int64_t)surf->width;
    if (sb > (int64_t)surf->height) sb = (int64_t)surf->height;
    int64_t sw = sr - sl;
    int64_t sh = sb - st;
    if (sw <= 0 || sh <= 0) {
        return false;
    }

    size_t row_bytes = 0u;
    size_t slice_off = 0u;
    size_t slice_bytes = 0u;
    size_t slice_end = 0u;
    if (PROVEN_CKD_MUL(&row_bytes, (size_t)surf->width, 4u) ||
        PROVEN_CKD_MUL(&slice_off, (size_t)st, row_bytes) ||
        PROVEN_CKD_MUL(&slice_bytes, (size_t)sh, row_bytes) ||
        PROVEN_CKD_ADD(&slice_end, slice_off, slice_bytes) ||
        slice_end > surf->pixels_size) {
        return false;
    }

    /* Slice starting at row `st` of height `sh` so ySrc=0 is exact top-down without GDI ambiguity. */
    const uint8_t *slice_bits = surf->pixels + slice_off;
    BITMAPINFO bmi = { 0 };
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)surf->width;
    bmi.bmiHeader.biHeight = -(LONG)sh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (crisp_nearest) {
        SetStretchBltMode(hdc, COLORONCOLOR);
    } else {
        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
    }
    int lines = StretchDIBits(
        hdc,
        dst_rect.left, dst_rect.top, (int)dst_w64, (int)dst_h64,
        (int)sl, 0, (int)sw, (int)sh,
        slice_bits,
        &bmi,
        DIB_RGB_COLORS,
        SRCCOPY);
    return lines > 0 && (DWORD)lines != GDI_ERROR;
}

uint32_t rs_win_session_get_monitor_count(rs_win_session_t *s, uint32_t *out_max_monitors) {
    if (s == nullptr) {
        if (out_max_monitors != nullptr) *out_max_monitors = 1u;
        return 0u;
    }

    EnterCriticalSection(&s->display_lock);
    uint32_t ex = s->extra_disp_count;
    if (ex > RS_WIN_MAX_MONITORS - 1u) ex = RS_WIN_MAX_MONITORS - 1u;

    uint32_t count = 0u;
    uint32_t max_mons = RS_WIN_MAX_MONITORS;
    if (ex > 0u) {
        count = 1u + ex;
        max_mons = count;
    } else if (s->disp.head_count > 0u) {
        count = s->disp.head_count;
        if (count > RS_WIN_MAX_MONITORS) count = RS_WIN_MAX_MONITORS;
        if (s->disp.max_heads > 0u && s->disp.max_heads < RS_WIN_MAX_MONITORS) {
            max_mons = s->disp.max_heads;
        }
    } else {
        const rs_surface_t *prim = rs_display_primary(&s->disp);
        if (prim != nullptr && prim->width > 0u && prim->height > 0u) {
            count = 1u;
        }
    }
    LeaveCriticalSection(&s->display_lock);

    if (out_max_monitors != nullptr) *out_max_monitors = max_mons;
    return count;
}

bool rs_win_session_get_monitor_info(
    rs_win_session_t *s,
    uint32_t mon_idx,
    rs_win_monitor_info_t *out) {
    if (out == nullptr) return false;
    memset(out, 0, sizeof(*out));
    if (s == nullptr || mon_idx >= RS_WIN_MAX_MONITORS) return false;

    EnterCriticalSection(&s->display_lock);
    uint32_t ex = s->extra_disp_count;
    if (ex > RS_WIN_MAX_MONITORS - 1u) ex = RS_WIN_MAX_MONITORS - 1u;
    if (ex > 0u) {
        if (mon_idx == 0u) {
            const rs_surface_t *prim = rs_display_primary(&s->disp);
            out->display_id = 0u;
            if (prim != nullptr && prim->width > 0u && prim->height > 0u) {
                out->active = true;
                out->width = prim->width;
                out->height = prim->height;
            }
            LeaveCriticalSection(&s->display_lock);
            return out->active;
        }
        uint32_t k = mon_idx - 1u;
        LeaveCriticalSection(&s->display_lock);
        if (k >= ex) return false;
        rs_win_extra_disp_t *ed = &s->extra_disp[k];
        if (InterlockedCompareExchange(&ed->up, 0, 0) == 0) return false;
        EnterCriticalSection(&ed->lock);
        const rs_surface_t *prim = rs_display_primary(&ed->disp);
        out->display_id = ed->channel_id;
        if (prim != nullptr && prim->width > 0u && prim->height > 0u) {
            out->active = true;
            out->width = prim->width;
            out->height = prim->height;
        }
        LeaveCriticalSection(&ed->lock);
        return out->active;
    }

    bool ok = false;
    if (s->disp.head_count > 0u) {
        if (mon_idx < s->disp.head_count && mon_idx < RS_DISPLAY_MAX_HEADS) {
            const rs_display_head_t *h = &s->disp.heads[mon_idx];
            out->display_id = (uint8_t)h->id;
            out->x = (int32_t)h->x;
            out->y = (int32_t)h->y;
            if (h->active && h->width > 0u && h->height > 0u) {
                out->active = true;
                out->width = h->width;
                out->height = h->height;
                ok = true;
            }
        }
    } else if (mon_idx == 0u) {
        const rs_surface_t *prim = rs_display_primary(&s->disp);
        out->display_id = 0u;
        if (prim != nullptr && prim->width > 0u && prim->height > 0u) {
            out->active = true;
            out->width = prim->width;
            out->height = prim->height;
            ok = true;
        }
    }
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

/* Copies a surface into the mapped texture, or, when it is not mapped for this size, says which
 * size to map: mapping must wait until the lock is free. */
static bool rs_fill_d3d11(
    rs_win_d3d11_t *d3d, const rs_surface_t *surf, RECT src_rect, uint32_t *map_w, uint32_t *map_h) {
    if (surf == nullptr || surf->pixels == nullptr) return false;
    if (!rs_win_d3d11_mapped(d3d, surf->width, surf->height)) {
        *map_w = surf->width;
        *map_h = surf->height;
        return false;
    }
    return rs_win_d3d11_fill_bgra(d3d, surf->pixels, surf->pixels_size, surf->width, surf->height, src_rect);
}

/* The part under the display lock: finds the monitor's picture and paints it (GDI) or copies it
 * for the present after this (D3D11). */
static bool rs_render_locked_part(
    rs_win_session_t *s,
    uint32_t mon_idx,
    HDC hdc,
    rs_win_d3d11_t *d3d,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest,
    uint32_t *map_w,
    uint32_t *map_h) {
    if (s == nullptr || mon_idx >= RS_WIN_MAX_MONITORS) return false;
    if (d3d == nullptr && hdc == nullptr) return false;

    EnterCriticalSection(&s->display_lock);
    uint32_t ex = s->extra_disp_count;
    if (ex > RS_WIN_MAX_MONITORS - 1u) ex = RS_WIN_MAX_MONITORS - 1u;
    if (ex > 0u && mon_idx > 0u) {
        uint32_t k = mon_idx - 1u;
        LeaveCriticalSection(&s->display_lock);
        if (k >= ex) return false;
        rs_win_extra_disp_t *ed = &s->extra_disp[k];
        InterlockedExchange(&ed->frame_pending, 0);
        EnterCriticalSection(&ed->lock);
        const rs_surface_t *prim = rs_display_primary(&ed->disp);
        bool ok = (d3d != nullptr)
            ? rs_fill_d3d11(d3d, prim, src_rect, map_w, map_h)
            : rs_paint_surface_slice(prim, hdc, src_rect, dst_rect, crisp_nearest);
        LeaveCriticalSection(&ed->lock);
        return ok;
    }

    if (mon_idx == 0u) {
        InterlockedExchange(&s->frame_pending, 0);
    }

    const rs_surface_t *surf = nullptr;
    RECT effective_src = src_rect;
    if (ex == 0u && s->disp.head_count > 0u) {
        uint32_t sid = 0u;
        rs_spice_rect_t hrect = { 0 };
        if (!rs_display_get_head_rect(&s->disp, mon_idx, &sid, &hrect)) {
            LeaveCriticalSection(&s->display_lock);
            return false;
        }
        surf = rs_display_find_surface(&s->disp, sid);
        if (src_rect.right <= src_rect.left || src_rect.bottom <= src_rect.top) {
            effective_src.left = hrect.left;
            effective_src.top = hrect.top;
            effective_src.right = hrect.right;
            effective_src.bottom = hrect.bottom;
        } else {
            int64_t l = (int64_t)hrect.left + (int64_t)src_rect.left;
            int64_t t = (int64_t)hrect.top + (int64_t)src_rect.top;
            int64_t r = (int64_t)hrect.left + (int64_t)src_rect.right;
            int64_t b = (int64_t)hrect.top + (int64_t)src_rect.bottom;
            if (l < (int64_t)hrect.left) l = (int64_t)hrect.left;
            if (t < (int64_t)hrect.top) t = (int64_t)hrect.top;
            if (r > (int64_t)hrect.right) r = (int64_t)hrect.right;
            if (b > (int64_t)hrect.bottom) b = (int64_t)hrect.bottom;
            if (r <= l || b <= t) {
                LeaveCriticalSection(&s->display_lock);
                return false;
            }
            effective_src.left = (LONG)l;
            effective_src.top = (LONG)t;
            effective_src.right = (LONG)r;
            effective_src.bottom = (LONG)b;
        }
    } else if (mon_idx == 0u) {
        surf = rs_display_primary(&s->disp);
    }

    bool ok = (d3d != nullptr)
        ? rs_fill_d3d11(d3d, surf, effective_src, map_w, map_h)
        : rs_paint_surface_slice(surf, hdc, effective_src, dst_rect, crisp_nearest);
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

bool rs_win_session_paint_monitor(
    rs_win_session_t *s,
    uint32_t mon_idx,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest) {
    uint32_t w = 0u, h = 0u;
    return rs_render_locked_part(s, mon_idx, hdc, nullptr, src_rect, dst_rect, crisp_nearest, &w, &h);
}

bool rs_win_session_present_monitor_d3d11(
    rs_win_session_t *s,
    uint32_t mon_idx,
    struct rs_win_d3d11 *d3d,
    RECT src_rect,
    RECT dst_rect,
    int canvas_w,
    int canvas_h,
    bool crisp_nearest) {
    /* First pass: learns the size to map. The second fills; a third is for a size that changed
     * in between. Map and Present wait for the refresh, so they run without the display lock. */
    bool ok = false;
    for (int pass = 0; pass < 4 && !ok; ++pass) {
        uint32_t w = 0u, h = 0u;
        ok = rs_render_locked_part(s, mon_idx, nullptr, d3d, src_rect, dst_rect, crisp_nearest, &w, &h);
        if (!ok && (w == 0u || !rs_win_d3d11_map(d3d, w, h))) break;
    }
    if (!ok) {
        rs_win_d3d11_unmap(d3d);
        return false;
    }
    return rs_win_d3d11_present(d3d, dst_rect, canvas_w, canvas_h, crisp_nearest);
}

bool rs_win_session_paint_surface_ex(
    rs_win_session_t *s,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest) {
    return rs_win_session_paint_monitor(s, 0u, hdc, src_rect, dst_rect, crisp_nearest);
}

bool rs_win_session_paint_surface(rs_win_session_t *s, HDC hdc, RECT dst_rect) {
    RECT empty_src = { 0, 0, 0, 0 };
    return rs_win_session_paint_surface_ex(s, hdc, empty_src, dst_rect, false);
}

bool rs_win_session_sync_cursor(
    rs_win_session_t *s,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible,
    uint32_t scale_dpi) {
    if (s == nullptr || inout_gen == nullptr || inout_cursor == nullptr || out_visible == nullptr) {
        return false;
    }
    InterlockedExchange(&s->cursor_pending, 0);

    EnterCriticalSection(&s->cursor_lock);
    *out_visible = s->cursor.visible;
    uint64_t target_gen = s->cursor.generation;
    if (target_gen == *inout_gen) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    bool has_img = s->cursor.has_image && s->cursor.current.bgra != nullptr &&
                   s->cursor.current.width > 0u && s->cursor.current.height > 0u;
    if (!has_img) {
        *inout_gen = target_gen;
        LeaveCriticalSection(&s->cursor_lock);
        if (*inout_cursor != nullptr) {
            DestroyIcon(*inout_cursor);
            *inout_cursor = nullptr;
        }
        return true;
    }

    uint16_t w = s->cursor.current.width;
    uint16_t h = s->cursor.current.height;
    uint16_t hx = s->cursor.current.hot_x < w ? s->cursor.current.hot_x : (uint16_t)(w - 1u);
    uint16_t hy = s->cursor.current.hot_y < h ? s->cursor.current.hot_y : (uint16_t)(h - 1u);
    size_t px_bytes = s->cursor.current.bgra_size;
    size_t expected_px = (size_t)w * (size_t)h * 4u;
    if (px_bytes != expected_px) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    proven_result_mem_mut_t cp = s->alloc.alloc_fn(s->alloc.ctx, px_bytes, 16u);
    if (!proven_is_ok(cp.err)) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    memcpy(cp.value.ptr, s->cursor.current.bgra, px_bytes);
    LeaveCriticalSection(&s->cursor_lock);

    uint32_t dpi = (scale_dpi >= 96u) ? scale_dpi : 96u;
    uint32_t dw = w;
    uint32_t dh = h;
    uint32_t dhx = hx;
    uint32_t dhy = hy;
    if (dpi > 96u) {
        uint64_t tw = ((uint64_t)w * (uint64_t)dpi + 48u) / 96u;
        uint64_t th = ((uint64_t)h * (uint64_t)dpi + 48u) / 96u;
        if (tw < 1u) tw = 1u;
        if (th < 1u) th = 1u;
        if (tw > 256u || th > 256u) {
            if (tw >= th) {
                th = (th * 256u + (tw / 2u)) / tw;
                tw = 256u;
            } else {
                tw = (tw * 256u + (th / 2u)) / th;
                th = 256u;
            }
            if (tw < 1u) tw = 1u;
            if (th < 1u) th = 1u;
        }
        dw = (uint32_t)tw;
        dh = (uint32_t)th;
        dhx = (uint32_t)(((uint64_t)hx * (uint64_t)dw + (w / 2u)) / w);
        dhy = (uint32_t)(((uint64_t)hy * (uint64_t)dh + (h / 2u)) / h);
        if (dhx >= dw) dhx = dw - 1u;
        if (dhy >= dh) dhy = dh - 1u;
    }

    BITMAPV5HEADER bi = { 0 };
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = (LONG)dw;
    bi.bV5Height = -(LONG)dh;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00ff0000u;
    bi.bV5GreenMask = 0x0000ff00u;
    bi.bV5BlueMask = 0x000000ffu;
    bi.bV5AlphaMask = 0xff000000u;

    void *dib_bits = nullptr;
    HDC sdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(
        sdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &dib_bits, nullptr, 0u);
    ReleaseDC(nullptr, sdc);

    HBITMAP mask_bmp = nullptr;
    size_t mask_stride = (size_t)(((dw + 15u) / 16u) * 2u);
    proven_result_mem_mut_t mask_mem = s->alloc.alloc_fn(s->alloc.ctx, mask_stride * dh, 1u);
    if (proven_is_ok(mask_mem.err)) {
        memset(mask_mem.value.ptr, 0, mask_stride * dh);
        mask_bmp = CreateBitmap((int)dw, (int)dh, 1u, 1u, mask_mem.value.ptr);
        s->alloc.free_fn(s->alloc.ctx, mask_mem.value.ptr);
    }

    bool applied = false;
    if (color_bmp != nullptr && dib_bits != nullptr && mask_bmp != nullptr) {
        if (dw == w && dh == h) {
            memcpy(dib_bits, cp.value.ptr, px_bytes);
        } else {
            const uint32_t *src_px = (const uint32_t *)cp.value.ptr;
            uint32_t *dst_px = (uint32_t *)dib_bits;
            for (uint32_t y = 0u; y < dh; ++y) {
                uint32_t sy = (uint32_t)(((uint64_t)y * (uint64_t)h) / (uint64_t)dh);
                if (sy >= h) sy = h - 1u;
                const uint32_t *src_row = src_px + (size_t)sy * (size_t)w;
                uint32_t *dst_row = dst_px + (size_t)y * (size_t)dw;
                for (uint32_t x = 0u; x < dw; ++x) {
                    uint32_t sx = (uint32_t)(((uint64_t)x * (uint64_t)w) / (uint64_t)dw);
                    if (sx >= w) sx = w - 1u;
                    dst_row[x] = src_row[sx];
                }
            }
        }
        ICONINFO ii = {
            .fIcon = FALSE,
            .xHotspot = dhx,
            .yHotspot = dhy,
            .hbmMask = mask_bmp,
            .hbmColor = color_bmp,
        };
        HCURSOR new_cur = CreateIconIndirect(&ii);
        if (new_cur != nullptr) {
            if (*inout_cursor != nullptr) DestroyIcon(*inout_cursor);
            *inout_cursor = new_cur;
            *inout_gen = target_gen;
            applied = true;
        }
    }

    if (mask_bmp != nullptr) DeleteObject(mask_bmp);
    if (color_bmp != nullptr) DeleteObject(color_bmp);
    s->alloc.free_fn(s->alloc.ctx, cp.value.ptr);
    return applied;
}

#endif /* _WIN32 */
