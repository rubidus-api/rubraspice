/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_IMG_DECODERS_H
#define RUBRASPICE_IMG_DECODERS_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bounded dynamic GLZ history dictionary for cross-image GLZ_RGB / ZLIB_GLZ_RGB back-references */
#define RS_GLZ_HIST_INIT_SLOTS        256u
#define RS_GLZ_HIST_MAX_SLOTS         16384u
#define RS_GLZ_DICT_DEFAULT_MAX_BYTES (48u * 1024u * 1024u)

typedef struct {
    uint64_t id;
    uint8_t *bgra;      /* top-down 32-bit BGRX/BGRA pixels */
    size_t   size;      /* width * height * 4 */
    uint32_t width;
    uint32_t height;
} rs_glz_entry_t;

typedef struct {
    rs_glz_entry_t *entries;
    uint32_t        cap;
    size_t          total_bytes;
    size_t          max_bytes;
    uint32_t        count;
} rs_glz_dict_t;

void rs_glz_dict_init(rs_glz_dict_t *dict, size_t max_bytes);
void rs_glz_dict_reset(proven_allocator_t alloc, rs_glz_dict_t *dict);
const rs_glz_entry_t *rs_glz_dict_find(const rs_glz_dict_t *dict, uint64_t id);

/* Bounded LRU palette cache for BITMAP / LZ_PLT PAL_CACHE_ME & PAL_FROM_CACHE */
#define RS_PALETTE_CACHE_SLOTS 256u

typedef struct {
    bool     used;
    uint64_t id;
    uint64_t seq;
    uint16_t num_ents;
    uint32_t ents[256];
} rs_palette_entry_t;

typedef struct {
    rs_palette_entry_t *entries;
    uint32_t            cap;
    uint64_t            next_seq;
} rs_palette_cache_t;

void rs_palette_cache_init(rs_palette_cache_t *c);
void rs_palette_cache_clear(proven_allocator_t alloc, rs_palette_cache_t *c);
void rs_palette_cache_remove(rs_palette_cache_t *c, uint64_t id);
const rs_palette_entry_t *rs_palette_cache_find(rs_palette_cache_t *c, uint64_t id);
void rs_palette_cache_put(
    proven_allocator_t alloc,
    rs_palette_cache_t *c,
    uint64_t id,
    const uint32_t *ents,
    uint16_t num_ents);

/**
 * @brief Decode a SPICE_IMAGE_TYPE_BITMAP payload (after 18-byte descriptor) into top-down 32-bit BGRX/BGRA.
 */
[[nodiscard]] proven_err_t rs_decode_bitmap_ex(
    proven_allocator_t alloc,
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    rs_palette_cache_t *pal_cache,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha);

[[nodiscard]] proven_err_t rs_decode_bitmap(
    proven_mem_view_t msg,
    size_t payload_off,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode SPICE LZ_RGB / LZ_PLT / GLZ_RGB / ZLIB_GLZ_RGB into top-down 32-bit BGRX/BGRA.
 */
[[nodiscard]] proven_err_t rs_decode_lz_ex(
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
    bool *out_has_alpha);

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
 * @brief Decode LZ_A8/XXXA alpha stream into the alpha bytes (offset +3, stride 4) of an existing BGRA surface.
 */
[[nodiscard]] proven_err_t rs_decode_lz_alpha(
    proven_mem_view_t alpha_lz,
    uint32_t expected_w,
    uint32_t expected_h,
    bool top_down,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode an LZ4-compressed SPICE image payload (RS_SPICE_IMAGE_TYPE_LZ4) into top-down 32-bit BGRX/BGRA.
 */
[[nodiscard]] proven_err_t rs_decode_lz4_ex(
    proven_allocator_t alloc,
    proven_mem_view_t payload,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha);

[[nodiscard]] proven_err_t rs_decode_lz4(
    proven_allocator_t alloc,
    proven_mem_view_t payload,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

/**
 * @brief Decode a SPICE QUIC image stream (magic "QUIC" + 20-byte header + bitstream) into top-down 32-bit BGRX/BGRA.
 */
[[nodiscard]] proven_err_t rs_decode_quic_ex(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha);

[[nodiscard]] proven_err_t rs_decode_quic(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

#endif /* RUBRASPICE_IMG_DECODERS_H */
