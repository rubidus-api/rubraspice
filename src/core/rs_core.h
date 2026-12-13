/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CORE_H
#define RUBRASPICE_CORE_H

#include "proven.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @brief Return the build version view of RubraSpice.
 */
[[nodiscard]] proven_u8str_view_t rs_version_string(void);

/**
 * @brief Descriptor for a 32-bit SPICE primary or offscreen pixel surface.
 */
typedef struct {
    uint32_t width;
    uint32_t height;
    int32_t  stride;
    uint32_t bytes_per_pixel;
} rs_surface_spec_t;

/**
 * @brief Validate SPICE surface geometry and stride against integer overflow and quota.
 *
 * Only 32-bit surfaces (`bytes_per_pixel == 4`) are accepted. Negative strides
 * (bottom-up DIBs) are permitted except `INT32_MIN` (which cannot be negated).
 * `abs(stride)` must be at least `width * bytes_per_pixel`.
 */
[[nodiscard]] proven_err_t rs_surface_validate(
    const rs_surface_spec_t *spec,
    size_t max_bytes,
    size_t *out_total_bytes);

#endif /* RUBRASPICE_CORE_H */
