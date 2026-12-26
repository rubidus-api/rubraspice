/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_DISPLAY_H
#define RUBRASPICE_DISPLAY_H

#include "proven.h"

#include "rs_img_decoders.h"
#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RS_DISPLAY_INIT_SURFACES      16u
#define RS_DISPLAY_MAX_SURFACES       512u
#define RS_DISPLAY_TOTAL_SURFACES     8u    /* all surfaces together: this many of the largest */
#define RS_DISPLAY_INIT_CACHE_ITEMS   2048u
#define RS_DISPLAY_MAX_CACHE_ITEMS    16384u
#define RS_DISPLAY_CACHE_HASH_MIN     4096u
#define RS_DISPLAY_DEFAULT_QUOTA       (64u * 1024u * 1024u)
#define RS_DISPLAY_PIXMAP_CACHE_PIXELS (16u * 1024u * 1024u) /* 16 Mi px -> 64 MiB @ 4 Bpp */
#define RS_DISPLAY_GLZ_WINDOW_PIXELS   (8u * 1024u * 1024u)  /* 8 Mi px -> 32 MiB @ 4 Bpp; <= LZ_MAX_WINDOW_SIZE (2^25) */
#define RS_DISPLAY_GLZ_DICT_MAX_BYTES  RS_GLZ_DICT_DEFAULT_MAX_BYTES /* 48 MiB = 1.5x headroom */
#define RS_DISPLAY_MAX_STREAMS        64u  /* spice-server opens up to 50 (NUM_STREAMS) per channel */
#define RS_DISPLAY_INLINE_CLIP_RECTS  256u
#define RS_DISPLAY_MAX_CLIP_RECTS     4096u
#define RS_DISPLAY_MAX_HEADS          4u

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
    uint8_t *pixels;       /* top-down 32-bit BGRX/BGRA */
    size_t   pixels_size;
} rs_surface_t;

typedef struct {
    bool     used;
    bool     has_alpha;
    uint64_t id;
    uint32_t width;
    uint32_t height;
    uint8_t *pixels;
    size_t   size;
    uint64_t seq;
} rs_pixmap_entry_t;

typedef struct {
    rs_pixmap_entry_t *entries;
    size_t             entry_cap;
    uint32_t          *hash_buckets;
    size_t             hash_size;
    uint32_t           hash_tombstones;
    size_t             total_bytes;
    size_t             max_bytes;
    uint64_t           next_seq;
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
    rs_spice_rect_t  inline_rects[RS_DISPLAY_INLINE_CLIP_RECTS];
    rs_spice_rect_t *dyn_rects;
    size_t           count;
    bool             has_clip;
} rs_clip_list_t;

static inline const rs_spice_rect_t *rs_clip_rects(const rs_clip_list_t *c) {
    if (c == nullptr) return nullptr;
    return (c->dyn_rects != nullptr) ? c->dyn_rects : c->inline_rects;
}

/* The server's multimedia clock as this client knows it. MAIN sets it (MAIN_INIT and
 * MULTI_MEDIA_TIME), Display threads read it; one atomic word, so no lock. Zero: not known yet. */
typedef struct {
    _Atomic uint64_t v;                 /* 1 << 32 | (server ms - local ms) */
} rs_mm_clock_t;

void rs_mm_clock_set(rs_mm_clock_t *c, uint32_t server_ms, uint64_t local_ms);
bool rs_mm_clock_get(const rs_mm_clock_t *c, uint64_t local_ms, uint32_t *out_server_ms);

/* SPICE_MSGC_DISPLAY_STREAM_REPORT: how a stream's frames arrive, for the server's rate control. */
typedef struct {
    uint32_t stream_id;
    uint32_t unique_id;
    uint32_t start_mm_time;
    uint32_t end_mm_time;
    uint32_t num_frames;
    uint32_t num_drops;                 /* frames that came after their time (they are still shown) */
    int32_t  last_frame_delay;          /* last frame's time - the clock when it came */
} rs_stream_report_t;

enum { RS_STREAM_REPORT_BYTES = 32u };
void rs_stream_report_encode(const rs_stream_report_t *r, uint8_t out[RS_STREAM_REPORT_BYTES]);

typedef struct {
    bool               on;              /* the server asked with STREAM_ACTIVATE_REPORT */
    bool               due;             /* `ready` waits for rs_display_take_stream_report */
    uint32_t           max_window;
    uint32_t           timeout_ms;
    uint32_t           late_in_row;
    uint64_t           start_ms;
    rs_stream_report_t cur;
    rs_stream_report_t ready;
} rs_stream_report_state_t;

typedef struct {
    bool            active;
    uint32_t        id;
    uint32_t        surface_id;
    uint8_t         flags;
    uint32_t        codec_type;
    uint32_t        stream_width;
    uint32_t        stream_height;
    uint32_t        src_width;
    uint32_t        src_height;
    rs_spice_rect_t dest;
    rs_clip_list_t  clip;
    rs_stream_report_state_t report;
} rs_video_stream_t;

typedef struct {
    uint64_t msgs_total;
    uint64_t surface_creates;
    uint64_t draw_copy;
    uint64_t draw_fill;
    uint64_t copy_bits;
    uint64_t stream_frames;
    uint64_t streams_created;
    uint8_t  last_stream_codec;      /* RS_SPICE_VIDEO_CODEC_*, 0 = none yet */
    uint32_t last_stream_w;
    uint32_t last_stream_h;
    uint64_t stream_frames_by_codec[8];   /* index = codec type */
    uint64_t stream_errors_by_codec[8];   /* frames that failed to decode */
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
    rs_surface_t      *surfaces;
    size_t             surface_cap;
    uint32_t           primary_generation;
    bool               dirty_valid;
    rs_spice_rect_t    dirty_rect;
    bool               marked;
    rs_pixmap_cache_t  cache;
    rs_palette_cache_t pal_cache;
    rs_glz_dict_t      glz_dict;
    rs_video_stream_t  streams[RS_DISPLAY_MAX_STREAMS];
    uint8_t           *frame_buf;       /* decoded video frame, reused; freed when no stream is left */
    size_t             frame_cap;
    rs_decode_jpeg_fn        decode_jpeg_fn;
    rs_decode_video_fn       decode_video_fn;
    rs_stream_destroy_fn     stream_destroy_fn;
    rs_stream_destroy_all_fn stream_destroy_all_fn;
    void                    *cb_ctx;
    /* Optional: called around the decoding of a video frame, so a caller that holds a lock during
     * rs_display_handle_msg can let readers in meanwhile. Only the caller's thread may change the
     * state; `lock_fn` must have the lock again when it returns. Both or neither. */
    void                   (*unlock_fn)(void *lock_ctx);
    void                   (*lock_fn)(void *lock_ctx);
    void                    *lock_ctx;
    const rs_mm_clock_t     *mm_clock;      /* nullptr: no stream reports */
    uint64_t               (*now_ms_fn)(void);   /* nullptr: the monotonic clock */
    rs_display_stats_t stats;
    rs_display_head_t  heads[RS_DISPLAY_MAX_HEADS];
    uint32_t           head_count;
    uint32_t           max_heads;
    uint32_t           heads_generation;
    uint64_t           primary_draws;   /* draw messages since the primary surface was last made */
    bool               ever_drawn;      /* some draw arrived this session */
    /* The last primary's pixels, kept when it is destroyed: a guest whose display slept makes its
       screen again at the same size and redraws only what changes, as a real monitor keeps its
       picture. Used once by the next primary of the same size and format, then freed. */
    uint8_t           *kept_pixels;
    size_t             kept_size;
    uint32_t           kept_w, kept_h, kept_fmt;
    bool               primary_kept;    /* the current primary started from the kept picture */
    uint32_t           primary_keeps;   /* how many times a kept picture was used */
} rs_display_state_t;

void rs_display_init(
    rs_display_state_t *st,
    proven_allocator_t alloc,
    size_t max_surface_bytes);

void rs_display_destroy(rs_display_state_t *st);

/* Takes one stream report that is due; false when there is none. */
bool rs_display_take_stream_report(rs_display_state_t *st, rs_stream_report_t *out);

[[nodiscard]] const rs_surface_t *rs_display_primary(const rs_display_state_t *st);

[[nodiscard]] const rs_surface_t *rs_display_find_surface(
    const rs_display_state_t *st,
    uint32_t surface_id);

bool rs_display_get_head_rect(
    const rs_display_state_t *st,
    uint32_t head_idx,
    uint32_t *out_surface_id,
    rs_spice_rect_t *out_rect);

/* What a viewer can show for one head (monitor). */
typedef enum {
    RS_HEAD_NO_SURFACE = 0,  /* no primary surface yet: still connecting */
    RS_HEAD_OFF,             /* the guest lists the head with no size: its display is off (power saving) or unused */
    RS_HEAD_CHANGING,        /* the head names a surface that is missing or too small: a mode change in flight */
    RS_HEAD_SHOWN,           /* get_head_rect gives a rectangle to draw */
} rs_head_state_t;

/* The state of head `head_idx`; RS_HEAD_SHOWN exactly when rs_display_get_head_rect succeeds. */
[[nodiscard]] rs_head_state_t rs_display_head_state(const rs_display_state_t *st, uint32_t head_idx);

/* True when the guest made its primary surface again (after it slept, a reset, a mode change)
   and has drawn nothing on it yet: the new surface starts black, so the picture is not the guest's. */
[[nodiscard]] bool rs_display_primary_blank(const rs_display_state_t *st);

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
