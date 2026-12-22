/* SPDX-License-Identifier: MIT */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

#include "rs_spice_conn_internal.h"

#include "rs_wire.h"

#include <stdatomic.h>
#include <string.h>

void rs_spice_channel_reset_fields(rs_spice_channel_t *ch, bool init_atomics) {
    if (ch == nullptr) return;
    ch->tcp = (proven_net_conn_t){ 0 };
    ch->transport = (proven_transport_t){ 0 };
    ch->tunnel_conn = (proven_transport_t){ 0 };
    ch->tls_store = nullptr;
    ch->tls_config = nullptr;
    ch->owns_transport = false;
    ch->mini_header = false;
    ch->tx_serial = 0u;
    ch->ack_window = 0u;
    ch->ack_count = 0u;
    ch->ack_generation = 0u;
    ch->common_caps = 0u;
    ch->channel_caps = 0u;
    ch->connection_id = 0u;
    ch->channel_type = 0u;
    ch->channel_id = 0u;
    ch->max_msg_bytes = 0u;
    memset(ch->auth_mech, 0, sizeof(ch->auth_mech));
    ch->auth_ssf = 0u;
    if (init_atomics) {
        atomic_init(&ch->rx_bytes, 0u);
        atomic_init(&ch->tx_bytes, 0u);
        atomic_init(&ch->rx_msgs, 0u);
        atomic_init(&ch->tx_msgs, 0u);
    } else {
        atomic_store_explicit(&ch->rx_bytes, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->tx_bytes, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->rx_msgs, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->tx_msgs, 0u, memory_order_relaxed);
    }
}

void rs_diag_fail(
    rs_spice_diag_t *diag,
    rs_spice_stage_t stage,
    proven_err_t err,
    rs_spice_link_err_t lerr) {
    if (diag == nullptr) return;
    diag->stage = stage;
    diag->err = err;
    diag->link_err = lerr;
}

proven_err_t rs_read_exact(
    proven_transport_t t,
    uint8_t *dst,
    size_t len,
    proven_net_deadline_t until) {
    if (!proven_transport_is_valid(t)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return PROVEN_OK;
    }
    if (dst == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t got = 0;
    while (got < len) {
        proven_result_size_t r = proven_transport_read(
            t,
            (proven_mem_mut_t){ .ptr = dst + got, .size = len - got },
            until);
        if (!proven_is_ok(r.err)) {
            return r.err;
        }
        if (r.value == 0) {
            return PROVEN_ERR_EOF;
        }
        got += r.value;
    }
    return PROVEN_OK;
}

proven_err_t rs_write_all(
    proven_transport_t t,
    const uint8_t *src,
    size_t len,
    proven_net_deadline_t until) {
    if (!proven_transport_is_valid(t)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return PROVEN_OK;
    }
    if (src == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_result_size_t w = proven_transport_write_all(
        t,
        (proven_mem_view_t){ .ptr = src, .size = len },
        until);
    return w.err;
}

proven_err_t rs_spice_channel_write_msg(
    rs_spice_channel_t *ch,
    uint16_t type,
    proven_mem_view_t body,
    proven_net_deadline_t until) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (body.size > 0 && body.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (body.size > UINT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }

    uint8_t hdr[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = 0;
    if (ch->mini_header) {
        rs_put_u16_le(hdr + 0, type);
        rs_put_u32_le(hdr + 2, (uint32_t)body.size);
        hdr_len = RS_SPICE_MINI_HEADER_SIZE;
    } else {
        uint64_t serial = ++ch->tx_serial;
        rs_put_u64_le(hdr + 0, serial);
        rs_put_u16_le(hdr + 8, type);
        rs_put_u32_le(hdr + 10, (uint32_t)body.size);
        rs_put_u32_le(hdr + 14, 0u); /* sub_list */
        hdr_len = RS_SPICE_FULL_HEADER_SIZE;
    }

    proven_err_t err = rs_write_all(ch->transport, hdr, hdr_len, until);
    if (!proven_is_ok(err)) {
        return err;
    }
    if (body.size > 0) {
        err = rs_write_all(ch->transport, body.ptr, body.size, until);
        if (!proven_is_ok(err)) {
            return err;
        }
    }
    atomic_fetch_add_explicit(&ch->tx_bytes, (uint64_t)hdr_len + (uint64_t)body.size, memory_order_relaxed);
    atomic_fetch_add_explicit(&ch->tx_msgs, 1u, memory_order_relaxed);
    return PROVEN_OK;
}

static proven_err_t rs_spice_channel_finish_read_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    uint8_t *hdr_buf,
    size_t got_hdr,
    size_t hdr_len,
    proven_net_deadline_t io_until,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    proven_err_t err = PROVEN_OK;
    if (got_hdr < hdr_len) {
        err = rs_read_exact(ch->transport, hdr_buf + got_hdr, hdr_len - got_hdr, io_until);
        if (!proven_is_ok(err)) {
            return err;
        }
    }

    if (ch->mini_header) {
        out_hdr->type = rs_get_u16_le(hdr_buf + 0);
        out_hdr->size = rs_get_u32_le(hdr_buf + 2);
    } else {
        out_hdr->serial = rs_get_u64_le(hdr_buf + 0);
        out_hdr->type = rs_get_u16_le(hdr_buf + 8);
        out_hdr->size = rs_get_u32_le(hdr_buf + 10);
        out_hdr->sub_list = rs_get_u32_le(hdr_buf + 14);
        if (out_hdr->sub_list != 0u) {
            return PROVEN_ERR_UNSUPPORTED;
        }
    }

    if ((size_t)out_hdr->size > ch->max_msg_bytes) {
        return PROVEN_ERR_OVERFLOW;
    }

    if (out_hdr->size > 0) {
        if (!proven_alloc_is_valid(alloc)) {
            return PROVEN_ERR_INVALID_ARG;
        }
        proven_result_mem_mut_t mem_res = alloc.alloc_fn(alloc.ctx, out_hdr->size, 1u);
        if (!proven_is_ok(mem_res.err)) {
            return mem_res.err;
        }
        err = rs_read_exact(ch->transport, mem_res.value.ptr, out_hdr->size, io_until);
        if (!proven_is_ok(err)) {
            alloc.free_fn(alloc.ctx, mem_res.value.ptr);
            return err;
        }
        out_body->ptr = mem_res.value.ptr;
        out_body->size = out_hdr->size;
    }

    atomic_fetch_add_explicit(&ch->rx_bytes, (uint64_t)hdr_len + (uint64_t)out_hdr->size, memory_order_relaxed);
    atomic_fetch_add_explicit(&ch->rx_msgs, 1u, memory_order_relaxed);

    if (ch->ack_window > 0 &&
        out_hdr->type != RS_SPICE_MSG_SET_ACK &&
        out_hdr->type != RS_SPICE_MSG_DISCONNECTING) {
        ++ch->ack_count;
        if (ch->ack_count >= ch->ack_window) {
            ch->ack_count = 0;
            proven_err_t ack_err = rs_spice_channel_write_msg(
                ch, RS_SPICE_MSGC_ACK, (proven_mem_view_t){ 0 }, io_until);
            if (!proven_is_ok(ack_err)) {
                if (out_body->size > 0) {
                    alloc.free_fn(alloc.ctx, out_body->ptr);
                    *out_body = (proven_mem_t){ 0 };
                }
                return ack_err;
            }
        }
    }

    return PROVEN_OK;
}

proven_err_t rs_spice_channel_read_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    proven_net_deadline_t until,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport) ||
        !proven_alloc_is_valid(alloc) ||
        out_hdr == nullptr || out_body == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_hdr = (rs_spice_msg_hdr_t){ 0 };
    *out_body = (proven_mem_t){ 0 };

    uint8_t hdr_buf[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = ch->mini_header ? RS_SPICE_MINI_HEADER_SIZE : RS_SPICE_FULL_HEADER_SIZE;
    return rs_spice_channel_finish_read_msg(
        ch, alloc, hdr_buf, 0u, hdr_len, until, out_hdr, out_body);
}

proven_err_t rs_spice_channel_poll_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    uint32_t poll_timeout_ms,
    uint32_t io_timeout_ms,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport) ||
        !proven_alloc_is_valid(alloc) ||
        out_hdr == nullptr || out_body == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_hdr = (rs_spice_msg_hdr_t){ 0 };
    *out_body = (proven_mem_t){ 0 };

    uint8_t hdr_buf[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = ch->mini_header ? RS_SPICE_MINI_HEADER_SIZE : RS_SPICE_FULL_HEADER_SIZE;
    proven_result_size_t r = proven_transport_read(
        ch->transport,
        (proven_mem_mut_t){ .ptr = hdr_buf, .size = hdr_len },
        proven_net_deadline_in(poll_timeout_ms));
    if (!proven_is_ok(r.err)) {
        return (r.err == PROVEN_ERR_TIMEOUT) ? PROVEN_ERR_AGAIN : r.err;
    }
    if (r.value == 0u) {
        return PROVEN_ERR_EOF;
    }

    return rs_spice_channel_finish_read_msg(
        ch, alloc, hdr_buf, r.value, hdr_len,
        proven_net_deadline_in(io_timeout_ms), out_hdr, out_body);
}

proven_err_t rs_spice_dispatch_msg_list(
    proven_mem_view_t list_body,
    rs_spice_submsg_cb_t cb,
    void *ctx) {
    if (cb == nullptr || list_body.ptr == nullptr || list_body.size < 2u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint16_t count = rs_get_u16_le(list_body.ptr);
    if (count > 256u) {
        return PROVEN_ERR_OVERFLOW;
    }
    size_t offsets_bytes = (size_t)count * 4u;
    size_t hdr_bytes = 0;
    if (PROVEN_CKD_ADD(&hdr_bytes, 2u, offsets_bytes) || list_body.size < hdr_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    size_t min_off = hdr_bytes;
    for (uint16_t i = 0; i < count; ++i) {
        uint32_t off = rs_get_u32_le(list_body.ptr + 2u + (size_t)i * 4u);
        if ((size_t)off < min_off) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        size_t sub_hdr_end = 0;
        if (PROVEN_CKD_ADD(&sub_hdr_end, (size_t)off, 6u) || sub_hdr_end > list_body.size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint16_t sub_type = rs_get_u16_le(list_body.ptr + (size_t)off + 0u);
        if (sub_type == RS_SPICE_MSG_LIST) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint32_t sub_size = rs_get_u32_le(list_body.ptr + (size_t)off + 2u);
        size_t sub_end = 0;
        if (PROVEN_CKD_ADD(&sub_end, sub_hdr_end, (size_t)sub_size) || sub_end > list_body.size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        min_off = sub_end;
        proven_mem_view_t sub_body = {
            .ptr = (sub_size > 0u) ? (list_body.ptr + sub_hdr_end) : nullptr,
            .size = (size_t)sub_size,
        };
        proven_err_t err = cb(ctx, sub_type, sub_body);
        if (!proven_is_ok(err)) {
            return err;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_spice_channel_handle_common(
    rs_spice_channel_t *ch,
    const rs_spice_msg_hdr_t *hdr,
    proven_mem_view_t body,
    proven_net_deadline_t until,
    bool *out_handled) {
    if (out_handled != nullptr) {
        *out_handled = false;
    }
    if (ch == nullptr || hdr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    switch (hdr->type) {
    case RS_SPICE_MSG_SET_ACK: {
        if (body.size < 8u || body.ptr == nullptr) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint32_t gen = rs_get_u32_le(body.ptr + 0);
        uint32_t win = rs_get_u32_le(body.ptr + 4);
        ch->ack_generation = gen;
        ch->ack_window = win;
        ch->ack_count = 0;
        uint8_t reply[4];
        rs_put_u32_le(reply, gen);
        if (out_handled != nullptr) *out_handled = true;
        return rs_spice_channel_write_msg(
            ch, RS_SPICE_MSGC_ACK_SYNC,
            (proven_mem_view_t){ .ptr = reply, .size = sizeof(reply) },
            until);
    }
    case RS_SPICE_MSG_PING: {
        if (body.size < 12u || body.ptr == nullptr) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint8_t pong[12];
        memcpy(pong, body.ptr, sizeof(pong));
        if (out_handled != nullptr) *out_handled = true;
        return rs_spice_channel_write_msg(
            ch, RS_SPICE_MSGC_PONG,
            (proven_mem_view_t){ .ptr = pong, .size = sizeof(pong) },
            until);
    }
    case RS_SPICE_MSG_DISCONNECTING:
        if (out_handled != nullptr) *out_handled = true;
        return PROVEN_ERR_EOF;
    case RS_SPICE_MSG_NOTIFY:
        if (out_handled != nullptr) *out_handled = true;
        return PROVEN_OK;
    default:
        return PROVEN_OK;
    }
}

typedef struct {
    rs_spice_channel_t   *ch;
    proven_net_deadline_t until;
    rs_spice_submsg_cb_t  cb;
    void                 *ctx;
} rs_spice_dispatch_ctx_t;

static proven_err_t rs_spice_dispatch_sub_cb(
    void *vctx,
    uint16_t sub_type,
    proven_mem_view_t sub_body) {
    rs_spice_dispatch_ctx_t *d = (rs_spice_dispatch_ctx_t *)vctx;
    rs_spice_msg_hdr_t shdr = {
        .type = sub_type,
        .size = (uint32_t)sub_body.size,
    };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        d->ch, &shdr, sub_body, d->until, &handled);
    if (!proven_is_ok(err) || handled) {
        return err;
    }
    return d->cb(d->ctx, sub_type, sub_body);
}

proven_err_t rs_spice_channel_dispatch_msg(
    rs_spice_channel_t *ch,
    const rs_spice_msg_hdr_t *hdr,
    proven_mem_view_t body,
    proven_net_deadline_t common_until,
    rs_spice_submsg_cb_t cb,
    void *ctx) {
    if (ch == nullptr || hdr == nullptr || cb == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (hdr->type == RS_SPICE_MSG_LIST) {
        rs_spice_dispatch_ctx_t dctx = {
            .ch = ch,
            .until = common_until,
            .cb = cb,
            .ctx = ctx,
        };
        return rs_spice_dispatch_msg_list(body, rs_spice_dispatch_sub_cb, &dctx);
    }
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        ch, hdr, body, common_until, &handled);
    if (!proven_is_ok(err) || handled) {
        return err;
    }
    return cb(ctx, hdr->type, body);
}

proven_err_t rs_spice_parse_main_init(
    proven_mem_view_t body,
    rs_spice_main_init_t *out) {
    if (out == nullptr || body.ptr == nullptr || body.size < 32u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    out->session_id = rs_get_u32_le(body.ptr + 0);
    out->display_channels_hint = rs_get_u32_le(body.ptr + 4);
    out->supported_mouse_modes = rs_get_u32_le(body.ptr + 8);
    out->current_mouse_mode = rs_get_u32_le(body.ptr + 12);
    out->agent_connected = rs_get_u32_le(body.ptr + 16);
    out->agent_tokens = rs_get_u32_le(body.ptr + 20);
    out->multi_media_time = rs_get_u32_le(body.ptr + 24);
    out->ram_hint = rs_get_u32_le(body.ptr + 28);
    return PROVEN_OK;
}

proven_err_t rs_spice_parse_channels_list(
    proven_mem_view_t body,
    rs_spice_channel_id_t *out_list,
    size_t cap,
    size_t *out_count) {
    if (out_count == nullptr || body.ptr == nullptr || body.size < 4u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t n = rs_get_u32_le(body.ptr);
    size_t needed = 0;
    if (PROVEN_CKD_MUL(&needed, (size_t)n, 2u) ||
        PROVEN_CKD_ADD(&needed, needed, 4u) ||
        body.size < needed) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (cap > 0 && out_list == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    size_t copy_n = (size_t)n < cap ? (size_t)n : cap;
    for (size_t i = 0; i < copy_n; ++i) {
        out_list[i].type = body.ptr[4u + i * 2u];
        out_list[i].id = body.ptr[4u + i * 2u + 1u];
    }
    *out_count = (size_t)n;
    if ((size_t)n > cap) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    return PROVEN_OK;
}

proven_err_t rs_spice_main_send_attach_channels(
    rs_spice_channel_t *ch,
    proven_net_deadline_t until) {
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_MAIN_ATTACH_CHANNELS, (proven_mem_view_t){ 0 }, until);
}

proven_err_t rs_spice_display_send_init(
    rs_spice_channel_t *ch,
    uint8_t pixmap_cache_id,
    int64_t pixmap_cache_size,
    uint8_t glz_dict_id,
    int32_t glz_dict_window_size,
    proven_net_deadline_t until) {
    uint8_t buf[14];
    buf[0] = pixmap_cache_id;
    rs_put_u64_le(buf + 1, (uint64_t)pixmap_cache_size);
    buf[9] = glz_dict_id;
    rs_put_i32_le(buf + 10, glz_dict_window_size);
    return rs_spice_channel_write_msg(
        ch,
        RS_SPICE_MSGC_DISPLAY_INIT,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) },
        until);
}

proven_err_t rs_spice_display_send_preferred_compression(
    rs_spice_channel_t *ch,
    uint8_t image_compression,
    proven_net_deadline_t until) {
    return rs_spice_channel_write_msg(
        ch,
        RS_SPICE_MSGC_DISPLAY_PREFERRED_COMPRESSION,
        (proven_mem_view_t){ .ptr = &image_compression, .size = 1u },
        until);
}

size_t rs_spice_encode_preferred_video_codecs(
    const uint8_t *codecs,
    size_t count,
    uint8_t *out,
    size_t cap) {
    if (codecs == nullptr || out == nullptr || count == 0u || count > 255u || cap < count + 1u) {
        return 0u;
    }
    out[0] = (uint8_t)count;
    memcpy(out + 1, codecs, count);
    return count + 1u;
}

proven_err_t rs_spice_display_send_preferred_video_codecs(
    rs_spice_channel_t *ch,
    const uint8_t *codecs,
    size_t count,
    proven_net_deadline_t until) {
    uint8_t buf[16];
    size_t n = rs_spice_encode_preferred_video_codecs(codecs, count, buf, sizeof(buf));
    if (n == 0u) return PROVEN_ERR_INVALID_ARG;
    return rs_spice_channel_write_msg(
        ch,
        RS_SPICE_MSGC_DISPLAY_PREFERRED_VIDEO_CODEC_TYPE,
        (proven_mem_view_t){ .ptr = buf, .size = n },
        until);
}

proven_err_t rs_spice_display_send_stream_report(
    rs_spice_channel_t *ch,
    const uint8_t report[32],
    proven_net_deadline_t until) {
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_DISPLAY_STREAM_REPORT, (proven_mem_view_t){ .ptr = report, .size = 32u }, until);
}

void rs_spice_channel_get_stats(
    const rs_spice_channel_t *ch,
    uint64_t *rx_bytes,
    uint64_t *tx_bytes,
    uint64_t *rx_msgs,
    uint64_t *tx_msgs) {
    if (ch == nullptr) {
        if (rx_bytes != nullptr) *rx_bytes = 0u;
        if (tx_bytes != nullptr) *tx_bytes = 0u;
        if (rx_msgs != nullptr) *rx_msgs = 0u;
        if (tx_msgs != nullptr) *tx_msgs = 0u;
        return;
    }
    if (rx_bytes != nullptr) *rx_bytes = atomic_load_explicit(&ch->rx_bytes, memory_order_relaxed);
    if (tx_bytes != nullptr) *tx_bytes = atomic_load_explicit(&ch->tx_bytes, memory_order_relaxed);
    if (rx_msgs != nullptr) *rx_msgs = atomic_load_explicit(&ch->rx_msgs, memory_order_relaxed);
    if (tx_msgs != nullptr) *tx_msgs = atomic_load_explicit(&ch->tx_msgs, memory_order_relaxed);
}

void rs_spice_channel_shutdown_io(const rs_spice_channel_t *ch) {
    if (ch == nullptr) return;
    if (proven_transport_is_valid(ch->tunnel_conn)) {
        (void)proven_transport_shutdown(ch->tunnel_conn);   /* wakes blocked reads and writes */
        return;
    }
    if (!proven_net_conn_is_open(&ch->tcp)) return;
#ifdef _WIN32
    SOCKET sock = (SOCKET)ch->tcp.internal.handle;
    if (sock != INVALID_SOCKET) {
        (void)shutdown(sock, SD_BOTH);
    }
#else
    int fd = (int)ch->tcp.internal.handle;
    if (fd >= 0) {
        (void)shutdown(fd, SHUT_RDWR);
    }
#endif
}

uint32_t rs_spice_channel_type_mask(const rs_spice_channel_id_t *list, size_t count) {
    uint32_t mask = 0u;
    if (list == nullptr) return 0u;
    for (size_t i = 0u; i < count; ++i) {
        if (list[i].type < 32u) mask |= (1u << list[i].type);
    }
    return mask;
}

bool rs_spice_channel_offered(bool have_list, uint32_t type_mask, uint8_t type) {
    if (!have_list) return true;
    if (type >= 32u) return false;
    return (type_mask & (1u << type)) != 0u;
}
