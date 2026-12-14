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

bool rs_win_d3d11_present_bgra(
    rs_win_d3d11_t *d3d,
    const uint8_t *pixels,
    size_t pixels_size,
    uint32_t surf_w,
    uint32_t surf_h,
    RECT src_rect,
    RECT dst_rect,
    int canvas_w,
    int canvas_h,
    bool crisp_nearest);

rs_win_d3d11_nv12_conv_t *rs_win_d3d11_nv12_create(proven_allocator_t alloc);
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
