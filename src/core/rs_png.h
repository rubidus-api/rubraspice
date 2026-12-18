/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_PNG_H
#define RUBRASPICE_PNG_H

/* A small PNG writer for rubraspice-cli's `shot` (plan script-runner): 8-bit RGB, one IDAT,
 * zlib from proven's deflate, CRC from proven_crc32. */

#include "proven.h"

#include <stdint.h>

/* Encodes the region (x, y, w, h) of a 32-bit BGRX image (`stride` bytes per row, alpha ignored)
 * as PNG into `out` (created here; the caller destroys it). The region must lie inside the image. */
[[nodiscard]] proven_err_t rs_png_encode_bgrx(
    proven_allocator_t alloc,
    const uint8_t *pixels, uint32_t width, uint32_t height, size_t stride,
    uint32_t x, uint32_t y, uint32_t w, uint32_t h,
    proven_u8str_t *out);

#endif /* RUBRASPICE_PNG_H */
