/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_DISPLAY_H
#define RUBRASPICE_DISPLAY_H

#include "proven.h"

#include "rs_img_decoders.h"
#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RS_DISPLAY_MAX_SURFACES     16u
#define RS_DISPLAY_MAX_CACHE_ITEMS  2048u
#define RS_DISPLAY_CACHE_HASH_SIZE  4096u
#define RS_DISPLAY_DEFAULT_QUOTA    (64u * 1024u * 1024u)
#define RS_DISPLAY_MAX_STREAMS      8u
#define RS_DISPLAY_MAX_CLIP_RECTS   256u
#define RS_DISPLAY_MAX_HEADS        4u

typedef proven_err_t (*rs_decode_jpeg_fn)(
    void *ctx,
    proven_mem_view_t jpeg_bytes,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

typedef proven_err_t (*rs_decode_video_fn)(
    void *ctx,
    uint32_t stream_id,
    uint32_t codec_type,
    proven_mem_view_t frame_bytes,
    uint32_t width,
    uint32_t height,
    uint8_t *out_bgra,
    size_t out_size);

typedef void (*rs_stream_destroy_fn)(void *ctx, uint32_t stream_id);
typedef void (*rs_stream_destroy_all_fn)(void *ctx);

typedef struct {
    bool     active;
    uint32_t id;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t flags;
    uint8_t *pixels;       /* top-down 32-bit BGRX */
    size_t   pixels_size;
} rs_surface_t;

typedef struct {
    bool     used;
    uint64_t id;
    uint32_t width;
    uint32_t height;
    uint8_t *pixels;
    size_t   size;
    uint64_t seq;
} rs_pixmap_entry_t;

typedef struct {
    rs_pixmap_entry_t entries[RS_DISPLAY_MAX_CACHE_ITEMS];
    uint16_t          hash_buckets[RS_DISPLAY_CACHE_HASH_SIZE];
    uint32_t          hash_tombstones;
    size_t            total_bytes;
    size_t            max_bytes;
    uint64_t          next_seq;
} rs_pixmap_cache_t;

typedef struct {
    bool     active;
    uint32_t id;
    uint32_t surface_id;
    uint32_t width;
    uint32_t height;
    uint32_t x;
    uint32_t y;
    uint32_t flags;
} rs_display_head_t;

typedef struct {
    bool            active;
    uint32_t        id;
    uint32_t        surface_id;
    uint32_t        codec_type;
    uint32_t        stream_width;
    uint32_t        stream_height;
    uint32_t        src_width;
    uint32_t        src_height;
    rs_spice_rect_t dest;
} rs_video_stream_t;

typedef struct {
    uint64_t msgs_total;
    uint64_t surface_creates;
    uint64_t draw_copy;
    uint64_t draw_fill;
    uint64_t copy_bits;
    uint64_t stream_frames;
    uint64_t img_bitmap;
    uint64_t img_quic;
    uint64_t img_lz;
    uint64_t img_glz;
    uint64_t img_lz4;
    uint64_t img_jpeg;
    uint64_t img_cache_hits;
    uint64_t unhandled_msgs;
    uint16_t last_unhandled_type;
    uint16_t last_error_msg_type;
    uint8_t  last_error_img_type;
    proven_err_t last_error;
} rs_display_stats_t;

typedef struct {
    proven_allocator_t alloc;
    size_t             max_surface_bytes;
    rs_surface_t       surfaces[RS_DISPLAY_MAX_SURFACES];
    uint32_t           primary_generation;
    bool               dirty_valid;
    rs_spice_rect_t    dirty_rect;
    bool               marked;
    rs_pixmap_cache_t  cache;
    rs_glz_dict_t      glz_dict;
    rs_video_stream_t  streams[RS_DISPLAY_MAX_STREAMS];
    rs_decode_jpeg_fn        decode_jpeg_fn;
    rs_decode_video_fn       decode_video_fn;
    rs_stream_destroy_fn     stream_destroy_fn;
    rs_stream_destroy_all_fn stream_destroy_all_fn;
    void                    *cb_ctx;
    rs_display_stats_t stats;
    rs_display_head_t  heads[RS_DISPLAY_MAX_HEADS];
    uint32_t           head_count;
    uint32_t           max_heads;
    uint32_t           heads_generation;
} rs_display_state_t;

void rs_display_init(
    rs_display_state_t *st,
    proven_allocator_t alloc,
    size_t max_surface_bytes);

void rs_display_destroy(rs_display_state_t *st);

[[nodiscard]] const rs_surface_t *rs_display_primary(const rs_display_state_t *st);

[[nodiscard]] const rs_surface_t *rs_display_find_surface(
    const rs_display_state_t *st,
    uint32_t surface_id);

bool rs_display_get_head_rect(
    const rs_display_state_t *st,
    uint32_t head_idx,
    uint32_t *out_surface_id,
    rs_spice_rect_t *out_rect);

void rs_display_clear_dirty(rs_display_state_t *st);

/**
 * @brief Decode and apply one SPICE Display channel server message.
 *
 * Unknown/unimplemented drawing commands increment `stats.unhandled_msgs`
 * without corrupting surfaces; malformed/out-of-bounds payloads return an error.
 */
[[nodiscard]] proven_err_t rs_display_handle_msg(
    rs_display_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t msg);

#endif /* RUBRASPICE_DISPLAY_H */
