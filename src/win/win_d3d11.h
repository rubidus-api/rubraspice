/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_D3D11_H
#define RUBRASPICE_WIN_D3D11_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "proven/allocator.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct rs_win_d3d11 rs_win_d3d11_t;
typedef struct rs_win_d3d11_nv12_conv rs_win_d3d11_nv12_conv_t;

rs_win_d3d11_t *rs_win_d3d11_create(
    HWND target_hwnd,
    proven_allocator_t alloc,
    char *out_desc,
    size_t desc_cap);

void rs_win_d3d11_destroy(rs_win_d3d11_t *d3d);

const char *rs_win_d3d11_backend_name(const rs_win_d3d11_t *d3d);

/* The device was lost (display sleep, driver reset or update, GPU hang): destroy it and create a
 * new one; the picture is uploaded whole on every present, so nothing else is needed. */
bool rs_win_d3d11_lost(const rs_win_d3d11_t *d3d);
/* The last present succeeded but was not shown (monitor off, session locked, window covered). */
bool rs_win_d3d11_occluded(const rs_win_d3d11_t *d3d);
/* For an occluded swap chain: true once a present would be shown again (DXGI_PRESENT_TEST). */
bool rs_win_d3d11_shown_again(rs_win_d3d11_t *d3d);

/* Showing a picture: map (no lock), fill (holding the lock that guards `pixels`), present (no
 * lock). Map and Present can wait for the monitor's refresh, so the lock is never held for them:
 * the Display thread would wait too. `fill` only copies memory. */
bool rs_win_d3d11_map(rs_win_d3d11_t *d3d, uint32_t surf_w, uint32_t surf_h);
/* True when mapped for exactly this size, so fill can take such a picture. */
bool rs_win_d3d11_mapped(const rs_win_d3d11_t *d3d, uint32_t surf_w, uint32_t surf_h);

bool rs_win_d3d11_fill_bgra(
    rs_win_d3d11_t *d3d,
    const uint8_t *pixels,
    size_t pixels_size,
    uint32_t surf_w,
    uint32_t surf_h,
    RECT src_rect);

/* Ends a map without showing it (nothing to do when not mapped). */
void rs_win_d3d11_unmap(rs_win_d3d11_t *d3d);

/* Shows the last filled picture; false when there is none. */
bool rs_win_d3d11_present(
    rs_win_d3d11_t *d3d,
    RECT dst_rect,
    int canvas_w,
    int canvas_h,
    bool crisp_nearest);

rs_win_d3d11_nv12_conv_t *rs_win_d3d11_nv12_create(proven_allocator_t alloc);
/* The converter's device was lost: destroy it and create a new one. */
bool rs_win_d3d11_nv12_lost(const rs_win_d3d11_nv12_conv_t *conv);
void rs_win_d3d11_nv12_destroy(rs_win_d3d11_nv12_conv_t *conv);

bool rs_win_d3d11_nv12_to_bgra(
    rs_win_d3d11_nv12_conv_t *conv,
    const uint8_t *nv12,
    size_t nv12_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint32_t plane_height,
    uint8_t *out_bgra);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_D3D11_H */
