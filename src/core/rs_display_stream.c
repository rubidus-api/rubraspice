/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include "rs_core.h"
#include "rs_wire.h"

#include <limits.h>

proven_err_t rs_handle_stream_create(rs_display_state_t *st, proven_mem_view_t msg) {
    if (msg.size < 56u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t surface_id = rs_get_u32_le(msg.ptr + 0);
    uint32_t id = rs_get_u32_le(msg.ptr + 4);
    uint32_t codec_type = rs_get_u32_le(msg.ptr + 12);
    uint32_t stream_w = rs_get_u32_le(msg.ptr + 24);
    uint32_t stream_h = rs_get_u32_le(msg.ptr + 28);
    uint32_t src_w = rs_get_u32_le(msg.ptr + 32);
    uint32_t src_h = rs_get_u32_le(msg.ptr + 36);
    rs_spice_rect_t dest = rs_read_rect(msg.ptr + 40);

    rs_video_stream_t *slot = nullptr;
    for (size_t i = 0; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (st->streams[i].active && st->streams[i].id == id) {
            if (st->stream_destroy_fn != nullptr) {
                st->stream_destroy_fn(st->cb_ctx, id);
            }
            slot = &st->streams[i];
            break;
        }
        if (slot == nullptr && !st->streams[i].active) {
            slot = &st->streams[i];
        }
    }
    if (slot == nullptr) return PROVEN_ERR_OUT_OF_BOUNDS;

    slot->active = true;
    slot->id = id;
    slot->surface_id = surface_id;
    slot->codec_type = codec_type;
    slot->stream_width = stream_w;
    slot->stream_height = stream_h;
    slot->src_width = src_w;
    slot->src_height = src_h;
    slot->dest = dest;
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

    if (st->decode_video_fn == nullptr &&
        !(vs->codec_type == RS_SPICE_VIDEO_CODEC_MJPEG && st->decode_jpeg_fn != nullptr)) {
        ++st->stats.unhandled_msgs;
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

    if (proven_is_ok(err)) {
        rs_clip_list_t no_clip = { 0 };
        rs_spice_rect_t src_area = { 0, 0, (int32_t)h, (int32_t)w };
        rs_blit_clipped(
            st, dst, dest, &no_clip, frame_mem.value.ptr, w, h, src_area,
            RS_SPICE_ROPD_OP_PUT, false, 255u, false, 0u);
        ++st->stats.stream_frames;
    } else if (err != PROVEN_ERR_AGAIN) {
        ++st->stats.unhandled_msgs;
    }
    st->alloc.free_fn(st->alloc.ctx, frame_mem.value.ptr);
    return PROVEN_OK;
}
