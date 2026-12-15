/* SPDX-License-Identifier: MIT */
#include "rs_vdagent.h"

#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

void rs_vdagent_rx_init(rs_vdagent_rx_t *rx, proven_allocator_t alloc, size_t max_msg_bytes) {
    if (rx == nullptr) return;
    memset(rx, 0, sizeof(*rx));
    rx->alloc = alloc;
    rx->max_msg_bytes = (max_msg_bytes == 0u) ? RS_VD_AGENT_MAX_MSG_BYTES : max_msg_bytes;
}

static void rs_vdagent_rx_reset_port(rs_vdagent_rx_t *rx, rs_vdagent_rx_port_t *p) {
    if (rx == nullptr || p == nullptr) return;
    if (p->cur_buf != nullptr && proven_alloc_is_valid(rx->alloc)) {
        rx->alloc.free_fn(rx->alloc.ctx, p->cur_buf);
    }
    memset(p, 0, sizeof(*p));
}

void rs_vdagent_rx_reset(rs_vdagent_rx_t *rx) {
    if (rx == nullptr) return;
    rs_vdagent_rx_reset_port(rx, &rx->stream);
}

void rs_vdagent_rx_destroy(rs_vdagent_rx_t *rx) {
    if (rx == nullptr) return;
    rs_vdagent_rx_reset(rx);
    memset(rx, 0, sizeof(*rx));
}

proven_err_t rs_vdagent_rx_feed(
    rs_vdagent_rx_t *rx,
    proven_mem_view_t main_agent_data_body,
    rs_vdagent_msg_cb_t cb,
    void *cb_ctx) {
    if (rx == nullptr || cb == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (main_agent_data_body.size == 0u) return PROVEN_OK;
    if (main_agent_data_body.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    /* MainChannel AGENT_DATA carries raw VDAgentMessage stream bytes without VDIChunkHeader */
    rs_vdagent_rx_port_t *rp = &rx->stream;
    if (rp->corrupt) return PROVEN_ERR_INVALID_FORMAT;

    const uint8_t *cp = main_agent_data_body.ptr;
    size_t clen = main_agent_data_body.size;
    size_t cpos = 0u;
    proven_err_t first_err = PROVEN_OK;

    while (cpos < clen) {
        if (rp->skip_remaining > 0u) {
            size_t avail = clen - cpos;
            size_t drop = (avail < rp->skip_remaining) ? avail : rp->skip_remaining;
            rp->skip_remaining -= drop;
            cpos += drop;
            continue;
        }

        if (!rp->in_msg) {
            size_t need_hdr = RS_VD_AGENT_MSG_HDR_SIZE - rp->hdr_have;
            size_t take = (clen - cpos < need_hdr) ? (clen - cpos) : need_hdr;
            memcpy(rp->hdr_buf + rp->hdr_have, cp + cpos, take);
            rp->hdr_have += take;
            cpos += take;
            if (rp->hdr_have < RS_VD_AGENT_MSG_HDR_SIZE) {
                continue;
            }

            uint32_t proto = rs_get_u32_le(rp->hdr_buf + 0u);
            uint32_t mtype = rs_get_u32_le(rp->hdr_buf + 4u);
            uint64_t opaque = rs_get_u64_le(rp->hdr_buf + 8u);
            uint32_t msize = rs_get_u32_le(rp->hdr_buf + 16u);
            if (proto != RS_VD_AGENT_PROTOCOL) {
                rs_vdagent_rx_reset_port(rx, rp);
                rp->corrupt = true;
                return PROVEN_ERR_INVALID_FORMAT;
            }
            if ((size_t)msize > rx->max_msg_bytes) {
                rs_vdagent_rx_reset_port(rx, rp);
                rp->skip_remaining = (size_t)msize;
                if (proven_is_ok(first_err)) first_err = PROVEN_ERR_OVERFLOW;
                continue;
            }

            rp->in_msg = true;
            rp->cur_type = mtype;
            rp->cur_opaque = opaque;
            rp->cur_size = msize;
            rp->cur_have = 0u;
            rp->cur_buf = nullptr;

            if (msize == 0u) {
                proven_err_t cb_err = cb(cb_ctx, rp->cur_type, rp->cur_opaque,
                                         (proven_mem_view_t){ 0 });
                rs_vdagent_rx_reset_port(rx, rp);
                if (!proven_is_ok(cb_err) && proven_is_ok(first_err)) first_err = cb_err;
                continue;
            }

            if (!proven_alloc_is_valid(rx->alloc)) {
                rs_vdagent_rx_reset_port(rx, rp);
                rp->skip_remaining = (size_t)msize;
                if (proven_is_ok(first_err)) first_err = PROVEN_ERR_INVALID_ARG;
                continue;
            }
            proven_result_mem_mut_t mem = rx->alloc.alloc_fn(rx->alloc.ctx, msize, 8u);
            if (!proven_is_ok(mem.err)) {
                rs_vdagent_rx_reset_port(rx, rp);
                rp->skip_remaining = (size_t)msize;
                if (proven_is_ok(first_err)) first_err = mem.err;
                continue;
            }
            rp->cur_buf = mem.value.ptr;
        }

        if (rp->in_msg && rp->cur_size > 0u) {
            size_t rem = (size_t)rp->cur_size - rp->cur_have;
            size_t take = (clen - cpos < rem) ? (clen - cpos) : rem;
            if (take > 0u) {
                memcpy(rp->cur_buf + rp->cur_have, cp + cpos, take);
                rp->cur_have += take;
                cpos += take;
            }
            if (rp->cur_have == (size_t)rp->cur_size) {
                proven_mem_view_t pv = {
                    .ptr = rp->cur_buf,
                    .size = (size_t)rp->cur_size,
                };
                proven_err_t cb_err = cb(cb_ctx, rp->cur_type, rp->cur_opaque, pv);
                rs_vdagent_rx_reset_port(rx, rp);
                if (!proven_is_ok(cb_err) && proven_is_ok(first_err)) first_err = cb_err;
            }
        }
    }
    return first_err;
}

proven_err_t rs_vdagent_chunk_message(
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload,
    rs_vdagent_chunk_cb_t cb,
    void *cb_ctx) {
    if (cb == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > 0u && payload.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > RS_VD_AGENT_MAX_MSG_BYTES) return PROVEN_ERR_OVERFLOW;

    uint8_t msg_hdr[RS_VD_AGENT_MSG_HDR_SIZE];
    rs_put_u32_le(msg_hdr + 0u, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(msg_hdr + 4u, type);
    rs_put_u64_le(msg_hdr + 8u, opaque);
    rs_put_u32_le(msg_hdr + 16u, (uint32_t)payload.size);

    size_t total = RS_VD_AGENT_MSG_HDR_SIZE + payload.size;
    size_t off = 0u;
    uint8_t frame[RS_VD_AGENT_MAX_DATA_SIZE];

    while (off < total) {
        size_t chunk_len = total - off;
        if (chunk_len > RS_VD_AGENT_MAX_DATA_SIZE) {
            chunk_len = RS_VD_AGENT_MAX_DATA_SIZE;
        }

        size_t written = 0u;
        if (off < RS_VD_AGENT_MSG_HDR_SIZE) {
            size_t hrem = RS_VD_AGENT_MSG_HDR_SIZE - off;
            size_t htake = (chunk_len < hrem) ? chunk_len : hrem;
            memcpy(frame, msg_hdr + off, htake);
            written += htake;
        }
        if (written < chunk_len) {
            size_t p_off = (off >= RS_VD_AGENT_MSG_HDR_SIZE) ? (off - RS_VD_AGENT_MSG_HDR_SIZE) : 0u;
            size_t ptake = chunk_len - written;
            memcpy(frame + written, payload.ptr + p_off, ptake);
        }

        proven_err_t err = cb(cb_ctx, (proven_mem_view_t){
            .ptr = frame,
            .size = chunk_len,
        });
        if (!proven_is_ok(err)) return err;
        off += chunk_len;
    }
    return PROVEN_OK;
}

bool rs_vdagent_caps_has(const uint32_t *caps, size_t cap_words, uint32_t bit) {
    if (caps == nullptr) return false;
    size_t w = (size_t)(bit / 32u);
    if (w >= cap_words) return false;
    return (caps[w] & (1u << (bit & 31u))) != 0u;
}

void rs_vdagent_caps_set(uint32_t *caps, size_t cap_words, uint32_t bit) {
    if (caps == nullptr) return;
    size_t w = (size_t)(bit / 32u);
    if (w >= cap_words) return;
    caps[w] |= (1u << (bit & 31u));
}

proven_err_t rs_vdagent_encode_announce_caps(
    bool request,
    uint32_t caps_word0,
    uint8_t out[8]) {
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    rs_put_u32_le(out + 0u, request ? 1u : 0u);
    rs_put_u32_le(out + 4u, caps_word0);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_announce_caps_ex(
    proven_mem_view_t payload,
    bool *out_request,
    uint32_t *out_caps,
    size_t caps_cap,
    size_t *out_words) {
    if (payload.ptr == nullptr || payload.size < 4u || (payload.size % 4u) != 0u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (out_caps != nullptr && caps_cap > 0u) {
        memset(out_caps, 0, caps_cap * sizeof(uint32_t));
    }
    if (out_request != nullptr) *out_request = (rs_get_u32_le(payload.ptr + 0u) != 0u);
    size_t nwords = (payload.size - 4u) / 4u;
    size_t copy_n = (nwords < caps_cap) ? nwords : caps_cap;
    if (out_caps != nullptr) {
        for (size_t i = 0u; i < copy_n; ++i) {
            out_caps[i] = rs_get_u32_le(payload.ptr + 4u + i * 4u);
        }
    }
    if (out_words != nullptr) *out_words = nwords;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_announce_caps(
    proven_mem_view_t payload,
    bool *out_request,
    uint32_t *out_caps0) {
    uint32_t w0 = 0u;
    size_t nwords = 0u;
    proven_err_t err = rs_vdagent_parse_announce_caps_ex(
        payload, out_request, &w0, 1u, &nwords);
    if (!proven_is_ok(err)) return err;
    if (out_caps0 != nullptr) *out_caps0 = (nwords > 0u) ? w0 : 0u;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_max_clipboard(
    int32_t max_bytes,
    uint8_t out[4]) {
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    rs_put_i32_le(out, max_bytes);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_max_clipboard(
    proven_mem_view_t payload,
    int32_t *out_max_bytes) {
    if (payload.ptr == nullptr || payload.size < 4u) return PROVEN_ERR_INVALID_FORMAT;
    if (out_max_bytes != nullptr) *out_max_bytes = rs_get_i32_le(payload.ptr);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_monitors_config(
    uint32_t width,
    uint32_t height,
    uint32_t depth,
    int32_t x,
    int32_t y,
    uint8_t out[28]) {
    if (out == nullptr || width == 0u || height == 0u) return PROVEN_ERR_INVALID_ARG;
    if (depth == 0u) depth = 32u;
    rs_put_u32_le(out + 0u, 1u);     /* num_of_monitors */
    rs_put_u32_le(out + 4u, 0u);     /* flags */
    /* VDAgentMonConfig field order: height, width, depth, x, y */
    rs_put_u32_le(out + 8u, height);
    rs_put_u32_le(out + 12u, width);
    rs_put_u32_le(out + 16u, depth);
    rs_put_i32_le(out + 20u, x);
    rs_put_i32_le(out + 24u, y);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_monitors_config(
    proven_mem_view_t payload,
    uint32_t *out_num,
    uint32_t *out_flags,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_depth,
    int32_t *out_x,
    int32_t *out_y) {
    if (payload.ptr == nullptr || payload.size < 8u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t num = rs_get_u32_le(payload.ptr + 0u);
    uint32_t flags = rs_get_u32_le(payload.ptr + 4u);
    if (out_num != nullptr) *out_num = num;
    if (out_flags != nullptr) *out_flags = flags;
    if (num == 0u) {
        if (out_width != nullptr) *out_width = 0u;
        if (out_height != nullptr) *out_height = 0u;
        if (out_depth != nullptr) *out_depth = 0u;
        if (out_x != nullptr) *out_x = 0;
        if (out_y != nullptr) *out_y = 0;
        return PROVEN_OK;
    }
    size_t need = 0u;
    if (PROVEN_CKD_MUL(&need, (size_t)num, 20u) ||
        PROVEN_CKD_ADD(&need, need, 8u) ||
        payload.size < need) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (out_height != nullptr) *out_height = rs_get_u32_le(payload.ptr + 8u);
    if (out_width != nullptr) *out_width = rs_get_u32_le(payload.ptr + 12u);
    if (out_depth != nullptr) *out_depth = rs_get_u32_le(payload.ptr + 16u);
    if (out_x != nullptr) *out_x = rs_get_i32_le(payload.ptr + 20u);
    if (out_y != nullptr) *out_y = rs_get_i32_le(payload.ptr + 24u);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_monitors_config_multi(
    const rs_vdagent_mon_cfg_t *mons,
    size_t count,
    uint32_t flags,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (mons == nullptr || count == 0u || count > RS_VD_AGENT_MAX_MONITORS ||
        out == nullptr || out_len == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    size_t total = 8u + count * 20u;
    if (cap < total) return PROVEN_ERR_OUT_OF_BOUNDS;

    rs_put_u32_le(out + 0u, (uint32_t)count);
    rs_put_u32_le(out + 4u, flags);
    for (size_t i = 0u; i < count; ++i) {
        uint8_t *dst = out + 8u + i * 20u;
        if (mons[i].width == 0u || mons[i].height == 0u) {
            rs_put_u32_le(dst + 0u, 0u);
            rs_put_u32_le(dst + 4u, 0u);
            rs_put_u32_le(dst + 8u, 0u);
            rs_put_i32_le(dst + 12u, 0);
            rs_put_i32_le(dst + 16u, 0);
        } else {
            uint32_t depth = (mons[i].depth == 0u) ? 32u : mons[i].depth;
            /* VDAgentMonConfig order: height, width, depth, x, y */
            rs_put_u32_le(dst + 0u, mons[i].height);
            rs_put_u32_le(dst + 4u, mons[i].width);
            rs_put_u32_le(dst + 8u, depth);
            rs_put_i32_le(dst + 12u, mons[i].x);
            rs_put_i32_le(dst + 16u, mons[i].y);
        }
    }
    *out_len = total;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_monitors_config_multi(
    proven_mem_view_t payload,
    rs_vdagent_mon_cfg_t *out_mons,
    size_t cap,
    size_t *out_count,
    uint32_t *out_flags) {
    if (payload.ptr == nullptr || payload.size < 8u || out_count == nullptr) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t num = rs_get_u32_le(payload.ptr + 0u);
    uint32_t flags = rs_get_u32_le(payload.ptr + 4u);
    if (out_flags != nullptr) *out_flags = flags;
    if (num > 64u) return PROVEN_ERR_OUT_OF_BOUNDS;
    size_t need = 0u;
    if (PROVEN_CKD_MUL(&need, (size_t)num, 20u) ||
        PROVEN_CKD_ADD(&need, need, 8u) ||
        payload.size < need) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if ((size_t)num > cap || (num > 0u && out_mons == nullptr)) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    for (size_t i = 0u; i < (size_t)num; ++i) {
        const uint8_t *src = payload.ptr + 8u + i * 20u;
        out_mons[i].height = rs_get_u32_le(src + 0u);
        out_mons[i].width  = rs_get_u32_le(src + 4u);
        out_mons[i].depth  = rs_get_u32_le(src + 8u);
        out_mons[i].x      = rs_get_i32_le(src + 12u);
        out_mons[i].y      = rs_get_i32_le(src + 16u);
    }
    *out_count = (size_t)num;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_clipboard_grab(
    bool has_selection,
    uint8_t selection,
    const uint32_t *types,
    size_t num_types,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (num_types > 0u && types == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (num_types > 256u) return PROVEN_ERR_OUT_OF_BOUNDS;
    size_t off = has_selection ? 4u : 0u;
    size_t needed = off + num_types * 4u;
    if (out_cap < needed) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (has_selection) {
        out[0] = selection;
        out[1] = 0u;
        out[2] = 0u;
        out[3] = 0u;
    }
    for (size_t i = 0u; i < num_types; ++i) {
        rs_put_u32_le(out + off + i * 4u, types[i]);
    }
    *out_len = needed;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_clipboard_grab(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_types,
    size_t types_cap,
    size_t *out_num_types) {
    if (out_num_types == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t off = has_selection ? 4u : 0u;
    if (payload.size < off || (payload.size > off && payload.ptr == nullptr)) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (has_selection) {
        if (payload.ptr == nullptr) return PROVEN_ERR_INVALID_FORMAT;
        if (out_selection != nullptr) *out_selection = payload.ptr[0];
    } else if (out_selection != nullptr) {
        *out_selection = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    }
    size_t rem = payload.size - off;
    if ((rem % 4u) != 0u) return PROVEN_ERR_INVALID_FORMAT;
    size_t n = rem / 4u;
    size_t copy_n = (n < types_cap) ? n : types_cap;
    if (out_types != nullptr) {
        for (size_t i = 0u; i < copy_n; ++i) {
            out_types[i] = rs_get_u32_le(payload.ptr + off + i * 4u);
        }
    }
    *out_num_types = n;
    if (n > types_cap && !(out_types == nullptr && types_cap == 0u)) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    return PROVEN_OK;
}

proven_err_t rs_vdagent_clipboard_grab_has_type(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t target_type,
    bool *out_found) {
    if (out_found == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_found = false;
    size_t off = has_selection ? 4u : 0u;
    if (payload.size < off || (payload.size > 0u && payload.ptr == nullptr)) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (has_selection) {
        if (payload.ptr == nullptr) return PROVEN_ERR_INVALID_FORMAT;
        if (out_selection != nullptr) *out_selection = payload.ptr[0];
    } else if (out_selection != nullptr) {
        *out_selection = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    }
    size_t rem = payload.size - off;
    if ((rem % 4u) != 0u) return PROVEN_ERR_INVALID_FORMAT;
    size_t n = rem / 4u;
    for (size_t i = 0u; i < n; ++i) {
        if (rs_get_u32_le(payload.ptr + off + i * 4u) == target_type) {
            *out_found = true;
            break;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_clipboard_request(
    bool has_selection,
    uint8_t selection,
    uint32_t type,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t off = has_selection ? 4u : 0u;
    size_t needed = off + 4u;
    if (out_cap < needed) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (has_selection) {
        out[0] = selection;
        out[1] = 0u;
        out[2] = 0u;
        out[3] = 0u;
    }
    rs_put_u32_le(out + off, type);
    *out_len = needed;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_clipboard_request(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_type) {
    size_t off = has_selection ? 4u : 0u;
    if (payload.ptr == nullptr || payload.size < off + 4u) return PROVEN_ERR_INVALID_FORMAT;
    if (has_selection) {
        if (out_selection != nullptr) *out_selection = payload.ptr[0];
    } else if (out_selection != nullptr) {
        *out_selection = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    }
    if (out_type != nullptr) *out_type = rs_get_u32_le(payload.ptr + off);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_clipboard_release(
    bool has_selection,
    uint8_t selection,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (!has_selection) {
        *out_len = 0u;
        return PROVEN_OK;
    }
    if (out_cap < 4u) return PROVEN_ERR_OUT_OF_BOUNDS;
    out[0] = selection;
    out[1] = 0u;
    out[2] = 0u;
    out[3] = 0u;
    *out_len = 4u;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_clipboard_data(
    bool has_selection,
    uint8_t selection,
    uint32_t type,
    proven_mem_view_t data,
    proven_allocator_t alloc,
    proven_mem_t *out_buf) {
    if (out_buf == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    if (data.size > 0u && data.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_buf = (proven_mem_t){ 0 };
    size_t off = has_selection ? 4u : 0u;
    size_t hdr_sz = off + 4u;
    size_t total = 0u;
    if (PROVEN_CKD_ADD(&total, hdr_sz, data.size) || total > RS_VD_AGENT_MAX_MSG_BYTES) {
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, total, 8u);
    if (!proven_is_ok(mem.err)) return mem.err;
    if (has_selection) {
        mem.value.ptr[0] = selection;
        mem.value.ptr[1] = 0u;
        mem.value.ptr[2] = 0u;
        mem.value.ptr[3] = 0u;
    }
    rs_put_u32_le(mem.value.ptr + off, type);
    if (data.size > 0u) {
        memcpy(mem.value.ptr + hdr_sz, data.ptr, data.size);
    }
    *out_buf = (proven_mem_t){ .ptr = mem.value.ptr, .size = total };
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_clipboard_data(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_type,
    proven_mem_view_t *out_data) {
    size_t off = has_selection ? 4u : 0u;
    size_t hdr_sz = off + 4u;
    if (payload.ptr == nullptr || payload.size < hdr_sz) return PROVEN_ERR_INVALID_FORMAT;
    if (has_selection) {
        if (out_selection != nullptr) *out_selection = payload.ptr[0];
    } else if (out_selection != nullptr) {
        *out_selection = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    }
    if (out_type != nullptr) *out_type = rs_get_u32_le(payload.ptr + off);
    if (out_data != nullptr) {
        size_t dlen = payload.size - hdr_sz;
        out_data->ptr = (dlen > 0u) ? (payload.ptr + hdr_sz) : nullptr;
        out_data->size = dlen;
    }
    return PROVEN_OK;
}

static bool rs_is_win_reserved_name(const char *s, size_t len) {
    if (s == nullptr || len == 0u) return false;
    size_t stem_len = len;
    for (size_t i = 0u; i < len; ++i) {
        if (s[i] == '.') {
            stem_len = i;
            break;
        }
    }
    while (stem_len > 0u && s[stem_len - 1u] == ' ') {
        --stem_len;
    }
    if (stem_len == 5u &&
        (unsigned char)s[3] == 0xC2u &&
        ((unsigned char)s[4] == 0xB9u ||
         (unsigned char)s[4] == 0xB2u ||
         (unsigned char)s[4] == 0xB3u)) {
        char pfx[4] = { 0 };
        for (size_t i = 0u; i < 3u; ++i) {
            unsigned char c = (unsigned char)s[i];
            if (c >= 'a' && c <= 'z') c = (unsigned char)(c - ('a' - 'A'));
            pfx[i] = (char)c;
        }
        if (strcmp(pfx, "COM") == 0 || strcmp(pfx, "LPT") == 0) {
            return true;
        }
    }
    if (stem_len < 3u || stem_len > 4u) return false;

    char up[5] = { 0 };
    for (size_t i = 0u; i < stem_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - ('a' - 'A'));
        up[i] = (char)c;
    }
    if (stem_len == 3u) {
        return strcmp(up, "CON") == 0 || strcmp(up, "PRN") == 0 ||
               strcmp(up, "AUX") == 0 || strcmp(up, "NUL") == 0;
    }
    if ((strncmp(up, "COM", 3) == 0 || strncmp(up, "LPT", 3) == 0) &&
        up[3] >= '0' && up[3] <= '9') {
        return true;
    }
    return false;
}

static size_t rs_utf8_seq_len(unsigned char lead) {
    if (lead < 0x80u) return 1u;
    if (lead >= 0xC2u && lead <= 0xDFu) return 2u;
    if (lead >= 0xE0u && lead <= 0xEFu) return 3u;
    if (lead >= 0xF0u && lead <= 0xF4u) return 4u;
    return 1u;
}

static bool rs_utf8_valid_multibyte(const uint8_t *p, size_t slen) {
    unsigned char b0 = p[0];
    unsigned char b1 = p[1];
    if (slen == 2u) {
        return (b0 >= 0xC2u && b0 <= 0xDFu) && ((b1 & 0xC0u) == 0x80u);
    }
    unsigned char b2 = p[2];
    if ((b2 & 0xC0u) != 0x80u) return false;
    if (slen == 3u) {
        if ((b1 & 0xC0u) != 0x80u) return false;
        if (b0 == 0xE0u && b1 < 0xA0u) return false; /* overlong */
        if (b0 == 0xEDu && b1 >= 0xA0u) return false; /* UTF-16 surrogate */
        return true;
    }
    if (slen == 4u) {
        unsigned char b3 = p[3];
        if ((b1 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
        if (b0 == 0xF0u && b1 < 0x90u) return false; /* overlong */
        if (b0 == 0xF4u && b1 >= 0x90u) return false; /* > U+10FFFF */
        return true;
    }
    return false;
}

proven_err_t rs_vdagent_sanitize_filename(
    proven_u8str_view_t raw,
    char *out,
    size_t cap) {
    if (out == nullptr || cap < 2u || raw.ptr == nullptr || raw.size == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    size_t start = 0u;
    for (size_t i = 0u; i < raw.size; ++i) {
        char ch = (char)raw.ptr[i];
        if (ch == '/' || ch == '\\') {
            start = i + 1u;
        }
    }
    if (start >= raw.size) return PROVEN_ERR_INVALID_ARG;
    proven_u8str_view_t base = proven_u8str_view_trim(
        proven_u8str_view_slice(raw, start, raw.size - start));
    if (base.size == 0u) return PROVEN_ERR_INVALID_ARG;

    size_t w = 0u;
    for (size_t i = 0u; i < base.size && w < cap - 1u;) {
        unsigned char ch = base.ptr[i];
        /* Strip Unicode Bidi control sequences (U+061C, U+200E-200F, U+202A-202E, U+2066-2069) */
        if (ch == 0xD8u && i + 1u < base.size && base.ptr[i + 1u] == 0x9Cu) {
            out[w++] = '_';
            i += 2u;
            continue;
        }
        if (ch == 0xE2u && i + 2u < base.size) {
            unsigned char b1 = base.ptr[i + 1u];
            unsigned char b2 = base.ptr[i + 2u];
            bool is_bidi = (b1 == 0x80u && ((b2 >= 0x8Eu && b2 <= 0x8Fu) || (b2 >= 0xAAu && b2 <= 0xAEu))) ||
                           (b1 == 0x81u && (b2 >= 0xA6u && b2 <= 0xA9u));
            if (is_bidi) {
                out[w++] = '_';
                i += 3u;
                continue;
            }
        }
        if (ch < 0x20u || ch == 0x7fu ||
            ch == '<' || ch == '>' || ch == ':' || ch == '"' ||
            ch == '/' || ch == '\\' || ch == '|' || ch == '?' || ch == '*') {
            out[w++] = '_';
            ++i;
            continue;
        }
        if (ch < 0x80u) {
            out[w++] = (char)ch;
            ++i;
            continue;
        }
        size_t slen = rs_utf8_seq_len(ch);
        if (slen == 1u) {
            /* Invalid orphan continuation or overlong byte (>= 0x80 with len 1) */
            out[w++] = '_';
            ++i;
            continue;
        }
        if (i + slen > base.size || w + slen > cap - 1u) {
            break;
        }
        bool seq_ok = rs_utf8_valid_multibyte(base.ptr + i, slen);
        if (!seq_ok) {
            out[w++] = '_';
            ++i;
            continue;
        }
        for (size_t k = 0u; k < slen; ++k) {
            out[w++] = (char)base.ptr[i + k];
        }
        i += slen;
    }
    while (w > 0u && (out[w - 1u] == ' ' || out[w - 1u] == '.')) {
        --w;
    }
    out[w] = '\0';
    if (w == 0u || strcmp(out, ".") == 0 || strcmp(out, "..") == 0 ||
        rs_is_win_reserved_name(out, w)) {
        out[0] = '\0';
        return PROVEN_ERR_INVALID_ARG;
    }
    return PROVEN_OK;
}

static proven_err_t rs_gkeyfile_unescape(
    proven_u8str_view_t raw,
    char *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || cap == 0u || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t w = 0u;
    for (size_t i = 0u; i < raw.size; ++i) {
        uint8_t c = raw.ptr[i];
        if (c == '\\' && i + 1u < raw.size) {
            ++i;
            uint8_t e = raw.ptr[i];
            switch (e) {
            case 's':  c = ' ';  break;
            case 'n':  c = '\n'; break;
            case 't':  c = '\t'; break;
            case 'r':  c = '\r'; break;
            case '\\': c = '\\'; break;
            default:   c = e;    break;
            }
        }
        if (w + 1u >= cap) {
            out[w] = '\0';
            return PROVEN_ERR_OUT_OF_BOUNDS;
        }
        out[w++] = (char)c;
    }
    out[w] = '\0';
    *out_len = w;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_file_xfer_start(
    uint32_t id,
    const char *filename_utf8,
    uint64_t file_size,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr || filename_utf8 == nullptr || out_cap < 16u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    char safe[768];
    if (!proven_is_ok(rs_vdagent_sanitize_filename(
            proven_u8str_view_from_cstr(filename_utf8), safe, sizeof(safe)))) {
        return PROVEN_ERR_INVALID_ARG;
    }
    rs_put_u32_le(out + 0u, id);
    int n = snprintf((char *)(out + 4u), out_cap - 4u,
                     "[vdagent-file-xfer]\nname=%s\nsize=%llu\n",
                     safe, (unsigned long long)file_size);
    if (n < 0 || (size_t)n >= out_cap - 4u) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    *out_len = 4u + (size_t)n;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_file_xfer_start(
    proven_mem_view_t payload,
    uint32_t *out_id,
    char *out_name,
    size_t name_cap,
    uint64_t *out_size) {
    if (payload.ptr == nullptr || payload.size < 8u || out_name == nullptr || name_cap < 2u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t id = rs_get_u32_le(payload.ptr + 0u);
    size_t text_len = payload.size - 4u;
    const uint8_t *text_ptr = payload.ptr + 4u;
    while (text_len > 0u && text_ptr[text_len - 1u] == 0u) {
        --text_len;
    }

    proven_u8str_view_t text = { .ptr = text_ptr, .size = text_len };
    proven_u8str_view_split_t lines = proven_u8str_view_split(text, PROVEN_LIT("\n"));
    proven_u8str_view_t raw_line = { 0 };
    bool saw_section = false;
    bool in_section = false;
    bool have_name = false;
    bool have_size = false;
    uint64_t parsed_size = 0u;
    char parsed_name[768] = { 0 };

    while (proven_u8str_view_split_next(&lines, &raw_line)) {
        proven_u8str_view_t line = proven_u8str_view_trim(raw_line);
        if (line.size == 0u) continue;
        if (line.ptr[0] == '[') {
            in_section = (proven_u8str_view_eq_ascii_ci(line, PROVEN_LIT("[vdagent-file-xfer]")) != 0);
            if (in_section) saw_section = true;
            continue;
        }
        if (!in_section) continue;
        proven_size_t eq = proven_u8str_view_find(line, 0u, PROVEN_LIT("="));
        if (eq == PROVEN_INDEX_NOT_FOUND) continue;
        proven_u8str_view_t k = proven_u8str_view_trim(proven_u8str_view_slice(line, 0u, eq));
        proven_u8str_view_t v = proven_u8str_view_trim(
            proven_u8str_view_slice(line, eq + 1u, line.size - (eq + 1u)));
        if (proven_u8str_view_eq_ascii_ci(k, PROVEN_LIT("name")) != 0) {
            char unesc[768] = { 0 };
            size_t ulen = 0u;
            if (!proven_is_ok(rs_gkeyfile_unescape(v, unesc, sizeof(unesc), &ulen))) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            char tmp_name[768] = { 0 };
            if (!proven_is_ok(rs_vdagent_sanitize_filename(
                    (proven_u8str_view_t){ .ptr = (const uint8_t *)unesc, .size = ulen },
                    tmp_name, sizeof(tmp_name)))) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            memcpy(parsed_name, tmp_name, sizeof(parsed_name));
            have_name = true;
        } else if (proven_u8str_view_eq_ascii_ci(k, PROVEN_LIT("size")) != 0) {
            if (have_size) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            proven_u64 sz64 = 0u;
            proven_size_t consumed = 0u;
            if (!proven_is_ok(proven_u8str_view_parse_u64(v, 10u, &consumed, &sz64)) ||
                consumed != v.size) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            parsed_size = sz64;
            have_size = true;
        }
    }

    if (!saw_section || !have_name || !have_size) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (strlen(parsed_name) >= name_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (out_id != nullptr) *out_id = id;
    strcpy(out_name, parsed_name);
    if (out_size != nullptr) *out_size = parsed_size;
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_file_xfer_status(
    uint32_t id,
    uint32_t result,
    uint8_t out[8]) {
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    rs_put_u32_le(out + 0u, id);
    rs_put_u32_le(out + 4u, result);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_file_xfer_status(
    proven_mem_view_t payload,
    uint32_t *out_id,
    uint32_t *out_result) {
    if (payload.ptr == nullptr || payload.size < 8u) return PROVEN_ERR_INVALID_FORMAT;
    if (out_id != nullptr) *out_id = rs_get_u32_le(payload.ptr + 0u);
    if (out_result != nullptr) *out_result = rs_get_u32_le(payload.ptr + 4u);
    return PROVEN_OK;
}

proven_err_t rs_vdagent_encode_file_xfer_data(
    uint32_t id,
    proven_mem_view_t data,
    proven_allocator_t alloc,
    proven_mem_t *out_buf) {
    if (out_buf == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    if (data.size > 0u && data.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_buf = (proven_mem_t){ 0 };
    size_t total = 0u;
    if (PROVEN_CKD_ADD(&total, 12u, data.size) || total > RS_VD_AGENT_MAX_MSG_BYTES) {
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, total, 8u);
    if (!proven_is_ok(mem.err)) return mem.err;
    rs_put_u32_le(mem.value.ptr + 0u, id);
    rs_put_u64_le(mem.value.ptr + 4u, (uint64_t)data.size);
    if (data.size > 0u) {
        memcpy(mem.value.ptr + 12u, data.ptr, data.size);
    }
    *out_buf = (proven_mem_t){ .ptr = mem.value.ptr, .size = total };
    return PROVEN_OK;
}

proven_err_t rs_vdagent_parse_file_xfer_data(
    proven_mem_view_t payload,
    uint32_t *out_id,
    proven_mem_view_t *out_data) {
    if (payload.ptr == nullptr || payload.size < 12u) return PROVEN_ERR_INVALID_FORMAT;
    uint32_t id = rs_get_u32_le(payload.ptr + 0u);
    uint64_t sz = rs_get_u64_le(payload.ptr + 4u);
    if (sz > (uint64_t)(payload.size - 12u)) return PROVEN_ERR_INVALID_FORMAT;
    if (out_id != nullptr) *out_id = id;
    if (out_data != nullptr) {
        out_data->ptr = (sz > 0u) ? (payload.ptr + 12u) : nullptr;
        out_data->size = (size_t)sz;
    }
    return PROVEN_OK;
}

proven_err_t rs_vdagent_normalize_line_endings(
    proven_allocator_t alloc,
    proven_u8str_view_t in,
    bool to_crlf,
    proven_u8str_t *out) {
    if (out == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    if (in.size > 0u && in.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    size_t out_len = 0u;
    for (size_t i = 0u; i < in.size; ++i) {
        uint8_t c = in.ptr[i];
        size_t add = 1u;
        if (to_crlf) {
            if (c == '\r') {
                if (i + 1u < in.size && in.ptr[i + 1u] == '\n') ++i;
                add = 2u;
            } else if (c == '\n') {
                add = 2u;
            }
        } else {
            if (c == '\r' && i + 1u < in.size && in.ptr[i + 1u] == '\n') {
                continue;
            }
        }
        if (PROVEN_CKD_ADD(&out_len, out_len, add)) return PROVEN_ERR_OVERFLOW;
    }

    size_t cap = (out_len > 0u) ? out_len : 1u;
    proven_result_u8str_t created = proven_u8str_create(alloc, cap);
    if (!proven_is_ok(created.err)) return created.err;
    proven_u8str_t s = created.value;

    uint8_t stage[4096];
    size_t slen = 0u;
    for (size_t i = 0u; i < in.size; ++i) {
        if (slen + 2u > sizeof(stage)) {
            proven_err_t err = proven_u8str_append(&s, (proven_u8str_view_t){
                .ptr = stage, .size = slen,
            });
            if (!proven_is_ok(err)) {
                proven_mem_wipe((proven_mem_mut_t){ .ptr = stage, .size = sizeof(stage) });
                proven_u8str_destroy(alloc, &s);
                return err;
            }
            slen = 0u;
        }
        uint8_t c = in.ptr[i];
        if (to_crlf) {
            if (c == '\r') {
                if (i + 1u < in.size && in.ptr[i + 1u] == '\n') ++i;
                stage[slen++] = '\r';
                stage[slen++] = '\n';
            } else if (c == '\n') {
                stage[slen++] = '\r';
                stage[slen++] = '\n';
            } else {
                stage[slen++] = c;
            }
        } else {
            if (c == '\r') {
                if (i + 1u < in.size && in.ptr[i + 1u] == '\n') continue;
                stage[slen++] = '\n';
            } else {
                stage[slen++] = c;
            }
        }
    }
    if (slen > 0u) {
        proven_err_t err = proven_u8str_append(&s, (proven_u8str_view_t){
            .ptr = stage, .size = slen,
        });
        if (!proven_is_ok(err)) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = stage, .size = sizeof(stage) });
            proven_u8str_destroy(alloc, &s);
            return err;
        }
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = stage, .size = sizeof(stage) });
    *out = s;
    return PROVEN_OK;
}

const char *rs_vdagent_xfer_status_name(uint32_t status) {
    switch (status) {
    case RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA:         return "CAN_SEND_DATA";
    case RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED:             return "CANCELLED";
    case RS_VD_AGENT_FILE_XFER_STATUS_ERROR:                 return "ERROR";
    case RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS:               return "SUCCESS";
    case RS_VD_AGENT_FILE_XFER_STATUS_NOT_ENOUGH_SPACE:      return "NOT_ENOUGH_SPACE";
    case RS_VD_AGENT_FILE_XFER_STATUS_SESSION_LOCKED:        return "SESSION_LOCKED";
    case RS_VD_AGENT_FILE_XFER_STATUS_VDAGENT_NOT_CONNECTED: return "VDAGENT_NOT_CONNECTED";
    case RS_VD_AGENT_FILE_XFER_STATUS_DISABLED:              return "DISABLED";
    default:                                                 return "UNKNOWN";
    }
}
