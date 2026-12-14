/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_IMG_DECODERS_H
#define RUBRASPICE_IMG_DECODERS_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bounded GLZ history entry for cross-image GLZ_RGB / ZLIB_GLZ_RGB back-references */
#define RS_GLZ_HIST_SLOTS 256u

typedef struct {
    uint64_t id;
    uint8_t *bgra;      /* top-down 32-bit BGRX/BGRA pixels */
    size_t   size;      /* width * height * 4 */
    uint32_t width;
    uint32_t height;
} rs_glz_entry_t;

typedef struct {
    rs_glz_entry_t entries[RS_GLZ_HIST_SLOTS];
    size_t         total_bytes;
    size_t         max_bytes;
    uint32_t       next_slot;
} rs_glz_dict_t;

void rs_glz_dict_init(rs_glz_dict_t *dict, size_t max_bytes);
void rs_glz_dict_reset(proven_allocator_t alloc, rs_glz_dict_t *dict);
const rs_glz_entry_t *rs_glz_dict_find(const rs_glz_dict_t *dict, uint64_t id);

/**
 * @brief Decode a SPICE_IMAGE_TYPE_BITMAP payload (after 18-byte descriptor) into top-down 32-bit BGRX.
 *
 * `msg` is the entire Display message buffer so inline/offset palette and chunk pointers
 * can be bounds-checked against `msg.size`. `payload_off` is the offset immediately after
 * the 18-byte SpiceImageDescriptor.
 */
[[nodiscard]] proven_err_t rs_decode_bitmap(
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode SPICE LZ_RGB / LZ_PLT / GLZ_RGB / ZLIB_GLZ_RGB into top-down 32-bit BGRX.
 *
 * `image_type` must be RS_SPICE_IMAGE_TYPE_LZ_RGB, LZ_PLT, GLZ_RGB, or ZLIB_GLZ_RGB.
 * If `glz_dict` is non-NULL and `image_type` is GLZ, the decoded image is recorded under `image_id`.
 */
[[nodiscard]] proven_err_t rs_decode_lz(
    proven_allocator_t alloc,
    uint8_t image_type,
    uint64_t image_id,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_glz_dict_t *glz_dict,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode LZ_A8 alpha stream into the alpha bytes (offset +3, stride 4) of an existing BGRA surface.
 */
[[nodiscard]] proven_err_t rs_decode_lz_alpha(
    proven_mem_view_t alpha_lz,
    uint32_t expected_w,
    uint32_t expected_h,
    bool top_down,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode an LZ4-compressed SPICE image payload (RS_SPICE_IMAGE_TYPE_LZ4) into top-down 32-bit BGRX.
 */
[[nodiscard]] proven_err_t rs_decode_lz4(
    proven_allocator_t alloc,
    proven_mem_view_t payload,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode a SPICE QUIC image stream (magic "QUIC" + 20-byte header + bitstream) into top-down 32-bit BGRX.
 */
[[nodiscard]] proven_err_t rs_decode_quic(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

#endif /* RUBRASPICE_IMG_DECODERS_H */
