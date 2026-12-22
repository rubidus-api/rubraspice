/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include "rs_core.h"
#include "rs_wire.h"

#include "proven/time.h"

#include <limits.h>
#include <stdatomic.h>
#include <string.h>

void rs_stream_frame_buf_free(rs_display_state_t *st) {
    if (st->frame_buf != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, st->frame_buf);
    }
    st->frame_buf = nullptr;
    st->frame_cap = 0u;
}

/* One buffer for every frame: a new multi-megabyte block per frame costs page faults each time. */
static proven_err_t rs_stream_frame_buf_ensure(rs_display_state_t *st, size_t need) {
    if (st->frame_buf != nullptr && st->frame_cap >= need) return PROVEN_OK;
    rs_stream_frame_buf_free(st);
    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, need, 16u);
    if (!proven_is_ok(mem.err)) return mem.err;
    memset(mem.value.ptr, 0, need);       /* a decoder that fills only part must not show old heap data */
    st->frame_buf = mem.value.ptr;
    st->frame_cap = need;
    return PROVEN_OK;
}

/* ---- STREAM_REPORT (the rules of spice-gtk's display_update_stream_report) ---- */

enum { RS_REPORT_LATE_IN_ROW = 3u };   /* this many late frames in a row: report before the window ends */

void rs_mm_clock_set(rs_mm_clock_t *c, uint32_t server_ms, uint64_t local_ms) {
    if (c == nullptr) return;
    atomic_store_explicit(&c->v, (1ull << 32) | (uint32_t)(server_ms - (uint32_t)local_ms), memory_order_relaxed);
}

bool rs_mm_clock_get(const rs_mm_clock_t *c, uint64_t local_ms, uint32_t *out_server_ms) {
    if (c == nullptr || out_server_ms == nullptr) return false;
    uint64_t v = atomic_load_explicit(&c->v, memory_order_relaxed);
    if ((v >> 32) == 0u) return false;
    *out_server_ms = (uint32_t)v + (uint32_t)local_ms;
    return true;
}

void rs_stream_report_encode(const rs_stream_report_t *r, uint8_t out[RS_STREAM_REPORT_BYTES]) {
    rs_put_u32_le(out + 0, r->stream_id);
    rs_put_u32_le(out + 4, r->unique_id);
    rs_put_u32_le(out + 8, r->start_mm_time);
    rs_put_u32_le(out + 12, r->end_mm_time);
    rs_put_u32_le(out + 16, r->num_frames);
    rs_put_u32_le(out + 20, r->num_drops);
    rs_put_u32_le(out + 24, (uint32_t)r->last_frame_delay);
    /* Audio delay "no playback": video is not timed by audio here. The server slows a stream whose
     * audio delay fell, so a made-up number would do harm. */
    rs_put_u32_le(out + 28, UINT32_MAX);
}

proven_err_t rs_handle_stream_activate_report(rs_display_state_t *st, proven_mem_view_t msg) {
    if (msg.size < 16u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t id = rs_get_u32_le(msg.ptr);
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (!st->streams[i].active || st->streams[i].id != id) continue;
        st->streams[i].report = (rs_stream_report_state_t){
            .on = true,
            .max_window = rs_get_u32_le(msg.ptr + 8),
            .timeout_ms = rs_get_u32_le(msg.ptr + 12),
            .cur = { .stream_id = id, .unique_id = rs_get_u32_le(msg.ptr + 4) },
        };
        break;
    }
    return PROVEN_OK;
}

/* A frame of `vs` came in; `mm_time` is when the server says it belongs. */
static void rs_stream_report_frame(rs_display_state_t *st, rs_video_stream_t *vs, uint32_t mm_time) {
    rs_stream_report_state_t *r = &vs->report;
    if (!r->on) return;
    uint64_t now = st->now_ms_fn != nullptr ? st->now_ms_fn() : (uint64_t)proven_time_monotonic_now() / 1000000u;
    uint32_t clock = 0u;
    if (!rs_mm_clock_get(st->mm_clock, now, &clock)) return;
    int32_t delay = mm_time != 0u ? (int32_t)(mm_time - clock) : 0;   /* 0: some guest drivers give no time */
    if (r->cur.num_frames == 0u) {
        r->cur.start_mm_time = mm_time;
        r->start_ms = now;
    }
    ++r->cur.num_frames;
    if (delay < 0) {
        ++r->cur.num_drops;
        ++r->late_in_row;
    } else {
        r->late_in_row = 0u;
    }
    if (r->cur.num_frames < r->max_window && now - r->start_ms < r->timeout_ms &&
        r->late_in_row < RS_REPORT_LATE_IN_ROW) {
        return;
    }
    r->cur.end_mm_time = mm_time;
    r->cur.last_frame_delay = delay;
    r->ready = r->cur;
    r->due = true;
    r->late_in_row = 0u;
    r->cur = (rs_stream_report_t){ .stream_id = r->ready.stream_id, .unique_id = r->ready.unique_id };
}

bool rs_display_take_stream_report(rs_display_state_t *st, rs_stream_report_t *out) {
    if (st == nullptr || out == nullptr) return false;
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (!st->streams[i].active || !st->streams[i].report.due) continue;
        st->streams[i].report.due = false;
        *out = st->streams[i].report.ready;
        return true;
    }
    return false;
}

static rs_video_stream_t *rs_stream_find(rs_display_state_t *st, uint32_t id) {
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (st->streams[i].active && st->streams[i].id == id) return &st->streams[i];
    }
    return nullptr;
}

proven_err_t rs_handle_stream_create(rs_display_state_t *st, proven_mem_view_t msg) {
    /* SPICE v2 STREAM_CREATE:
     * surface_id(4), id(4), flags(u8), codec_type(u8), stamp(u64),
     * stream_w(4), stream_h(4), src_w(4), src_h(4), dest(16), clip(>=1) = >=51 bytes */
    rs_wire_reader_t cur = rs_wire_reader_init(msg.ptr, msg.size);
    uint32_t surface_id = 0u, id = 0u, stream_w = 0u, stream_h = 0u, src_w = 0u, src_h = 0u;
    uint8_t flags = 0u, codec_type = 0u;
    const uint8_t *rect_p = nullptr;
    if (!rs_wire_read_u32_le(&cur, &surface_id) ||
        !rs_wire_read_u32_le(&cur, &id) ||
        !rs_wire_read_u8(&cur, &flags) ||
        !rs_wire_read_u8(&cur, &codec_type) ||
        !rs_wire_reader_skip(&cur, 8u) ||
        !rs_wire_read_u32_le(&cur, &stream_w) ||
        !rs_wire_read_u32_le(&cur, &stream_h) ||
        !rs_wire_read_u32_le(&cur, &src_w) ||
        !rs_wire_read_u32_le(&cur, &src_h) ||
        !rs_wire_reader_bytes(&cur, 16u, &rect_p)) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    rs_spice_rect_t dest = rs_read_rect(rect_p);
    size_t clip_pos = cur.pos;
    rs_clip_list_t clip;
    proven_err_t cerr = rs_parse_clip(st->alloc, msg, &clip_pos, &clip);
    if (!proven_is_ok(cerr)) return cerr;

    rs_video_stream_t *slot = nullptr;
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (st->streams[i].active && st->streams[i].id == id) {
            if (st->stream_destroy_fn != nullptr) {
                st->stream_destroy_fn(st->cb_ctx, id);
            }
            rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
            slot = &st->streams[i];
            break;
        }
        if (slot == nullptr && !st->streams[i].active) {
            slot = &st->streams[i];
        }
    }
    if (slot == nullptr) {
        rs_clip_list_destroy(st->alloc, &clip);
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    slot->active = true;
    slot->id = id;
    slot->surface_id = surface_id;
    slot->flags = flags;
    slot->codec_type = codec_type;
    slot->stream_width = stream_w;
    slot->stream_height = stream_h;
    slot->src_width = src_w;
    slot->src_height = src_h;
    slot->dest = dest;
    slot->clip = clip;
    slot->report = (rs_stream_report_state_t){ 0 };
    ++st->stats.streams_created;
    st->stats.last_stream_codec = codec_type;
    st->stats.last_stream_w = stream_w;
    st->stats.last_stream_h = stream_h;
    return PROVEN_OK;
}

proven_err_t rs_handle_stream_clip(rs_display_state_t *st, proven_mem_view_t msg) {
    if (msg.ptr == nullptr || msg.size < 5u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t id = rs_get_u32_le(msg.ptr + 0);
    size_t pos = 4u;
    rs_clip_list_t clip;
    proven_err_t err = rs_parse_clip(st->alloc, msg, &pos, &clip);
    if (!proven_is_ok(err)) return err;

    bool assigned = false;
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (st->streams[i].active && st->streams[i].id == id) {
            rs_clip_list_destroy(st->alloc, &st->streams[i].clip);
            st->streams[i].clip = clip;
            assigned = true;
            break;
        }
    }
    if (!assigned) {
        rs_clip_list_destroy(st->alloc, &clip);
    }
    return PROVEN_OK;
}

proven_err_t rs_handle_stream_data(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    bool sized) {
    size_t hdr_len = sized ? 36u : 12u;
    if (msg.size < hdr_len) return PROVEN_ERR_INVALID_FORMAT;

    uint32_t id = rs_get_u32_le(msg.ptr + 0);
    uint32_t w = 0, h = 0;
    rs_spice_rect_t dest = { 0 };
    uint32_t data_size = 0;
    if (sized) {
        w = rs_get_u32_le(msg.ptr + 8);
        h = rs_get_u32_le(msg.ptr + 12);
        dest = rs_read_rect(msg.ptr + 16);
        data_size = rs_get_u32_le(msg.ptr + 32);
    } else {
        data_size = rs_get_u32_le(msg.ptr + 8);
    }
    if (msg.size - hdr_len < (size_t)data_size) return PROVEN_ERR_INVALID_FORMAT;

    rs_video_stream_t *vs = rs_stream_find(st, id);
    if (vs == nullptr) return PROVEN_OK;
    rs_stream_report_frame(st, vs, rs_get_u32_le(msg.ptr + 4));
    if (!sized) {
        w = vs->stream_width;
        h = vs->stream_height;
        dest = vs->dest;
    }
    rs_surface_t *dst = rs_find_surface_mut(st, vs->surface_id);
    if (dst == nullptr || w == 0 || h == 0) return PROVEN_OK;

    size_t ci = (vs->codec_type < 8u) ? (size_t)vs->codec_type : 0u;
    if (st->decode_video_fn == nullptr &&
        !(vs->codec_type == RS_SPICE_VIDEO_CODEC_MJPEG && st->decode_jpeg_fn != nullptr)) {
        ++st->stats.unhandled_msgs;
        ++st->stats.stream_errors_by_codec[ci];
        return PROVEN_OK;
    }

    if (w > (uint32_t)(INT32_MAX / 4) || h > (uint32_t)INT32_MAX) return PROVEN_ERR_OVERFLOW;
    if (!proven_alloc_is_valid(st->alloc)) return PROVEN_ERR_INVALID_ARG;
    rs_surface_spec_t spec = {
        .width = w,
        .height = h,
        .stride = (int32_t)(w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t px_bytes = 0;
    proven_err_t err = rs_surface_validate(&spec, st->max_surface_bytes, &px_bytes);
    if (!proven_is_ok(err)) return err;

    err = rs_stream_frame_buf_ensure(st, px_bytes);
    if (!proven_is_ok(err)) return err;
    /* The buffer leaves the state while the lock may be open, so nothing can free it meanwhile. */
    uint8_t *frame = st->frame_buf;
    size_t frame_cap = st->frame_cap;
    st->frame_buf = nullptr;
    st->frame_cap = 0u;
    uint32_t codec_type = vs->codec_type;
    bool unlocked = st->unlock_fn != nullptr && st->lock_fn != nullptr;

    proven_mem_view_t payload = { .ptr = msg.ptr + hdr_len, .size = data_size };
    if (unlocked) st->unlock_fn(st->lock_ctx);
    if (codec_type == RS_SPICE_VIDEO_CODEC_MJPEG && st->decode_jpeg_fn != nullptr) {
        err = st->decode_jpeg_fn(st->cb_ctx, payload, w, h, frame, px_bytes);
    } else {
        err = st->decode_video_fn(
            st->cb_ctx, id, codec_type, payload, w, h, frame, px_bytes);
    }
    if (unlocked) st->lock_fn(st->lock_ctx);
    rs_stream_frame_buf_free(st);
    st->frame_buf = frame;
    st->frame_cap = frame_cap;
    vs = rs_stream_find(st, id);
    dst = vs != nullptr ? rs_find_surface_mut(st, vs->surface_id) : nullptr;
    if (dst == nullptr) return PROVEN_OK;       /* gone meanwhile */

    if (proven_is_ok(err)) {
        uint32_t area_w = w;
        uint32_t area_h = h;
        if (!sized) {
            if (vs->src_width > 0u && vs->src_width <= w) area_w = vs->src_width;
            if (vs->src_height > 0u && vs->src_height <= h) area_h = vs->src_height;
        }
        rs_spice_rect_t src_area = { 0, 0, (int32_t)area_h, (int32_t)area_w };
        /* Like spice-gtk: a stream without TOP_DOWN carries its rows bottom first */
        bool bottom_up = (vs->flags & RS_SPICE_STREAM_FLAG_TOP_DOWN) == 0u;
        rs_blit_put(st, dst, dest, &vs->clip, frame, w, h, src_area, bottom_up);
        ++st->stats.stream_frames;
        ++st->stats.stream_frames_by_codec[ci];
    } else if (err != PROVEN_ERR_AGAIN) {
        ++st->stats.unhandled_msgs;
        ++st->stats.stream_errors_by_codec[ci];
    }
    return PROVEN_OK;
}
