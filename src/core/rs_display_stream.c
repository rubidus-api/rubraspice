/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include "rs_core.h"
#include "rs_wire.h"

#include <limits.h>
#include <string.h>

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

    rs_video_stream_t *vs = nullptr;
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (st->streams[i].active && st->streams[i].id == id) {
            vs = &st->streams[i];
            break;
        }
    }
    if (vs == nullptr) return PROVEN_OK;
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

    proven_result_mem_mut_t frame_mem = st->alloc.alloc_fn(st->alloc.ctx, px_bytes, 16u);
    if (!proven_is_ok(frame_mem.err)) return frame_mem.err;

    proven_mem_view_t payload = { .ptr = msg.ptr + hdr_len, .size = data_size };
    if (vs->codec_type == RS_SPICE_VIDEO_CODEC_MJPEG && st->decode_jpeg_fn != nullptr) {
        err = st->decode_jpeg_fn(st->cb_ctx, payload, w, h, frame_mem.value.ptr, px_bytes);
    } else {
        err = st->decode_video_fn(
            st->cb_ctx, id, vs->codec_type, payload, w, h, frame_mem.value.ptr, px_bytes);
    }

    if (proven_is_ok(err) && (vs->flags & RS_SPICE_STREAM_FLAG_TOP_DOWN) == 0u && h > 1u) {
        /* Like spice-gtk: a stream without TOP_DOWN carries its rows bottom first */
        size_t row = (size_t)w * 4u;
        uint8_t *top = frame_mem.value.ptr;
        uint8_t *bot = top + (size_t)(h - 1u) * row;
        while (top < bot) {
            for (size_t k = 0u; k < row; ++k) {
                uint8_t t = top[k];
                top[k] = bot[k];
                bot[k] = t;
            }
            top += row;
            bot -= row;
        }
    }
    if (proven_is_ok(err)) {
        uint32_t area_w = w;
        uint32_t area_h = h;
        if (!sized) {
            if (vs->src_width > 0u && vs->src_width <= w) area_w = vs->src_width;
            if (vs->src_height > 0u && vs->src_height <= h) area_h = vs->src_height;
        }
        rs_spice_rect_t src_area = { 0, 0, (int32_t)area_h, (int32_t)area_w };
        rs_blit_clipped(
            st, dst, dest, &vs->clip, nullptr, frame_mem.value.ptr, w, h, src_area,
            RS_SPICE_ROPD_OP_PUT, false, false, false, 255u, false, 0u);
        ++st->stats.stream_frames;
        ++st->stats.stream_frames_by_codec[ci];
    } else if (err != PROVEN_ERR_AGAIN) {
        ++st->stats.unhandled_msgs;
        ++st->stats.stream_errors_by_codec[ci];
    }
    st->alloc.free_fn(st->alloc.ctx, frame_mem.value.ptr);
    return PROVEN_OK;
}
