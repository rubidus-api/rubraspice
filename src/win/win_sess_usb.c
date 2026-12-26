/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_log.h"

#include "proven/error.h"
#include "rs_wire.h"

#include <string.h>

typedef struct {
    rs_win_usb_slot_t     *slot;
    rs_win_usbdk_handle_t *dk;
    uint32_t               peer_caps;
    bool                   have_hello;
} rs_usb_slot_ctx_t;

static proven_err_t rs_usb_send_pkt(
    rs_win_usb_slot_t *slot,
    uint32_t type,
    uint64_t id,
    proven_mem_view_t thdr,
    proven_mem_view_t data) {
    rs_win_session_t *s = slot->parent;
    size_t hdr_bytes = RS_USB_HDR32_BYTES;
    size_t total = hdr_bytes + thdr.size + data.size;
    if (total > RS_USB_MAX_PKT_BYTES + hdr_bytes) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (s == nullptr || !proven_alloc_is_valid(s->alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t mem = s->alloc.alloc_fn(s->alloc.ctx, total, 16u);
    if (!proven_is_ok(mem.err)) return mem.err;
    uint8_t *buf = (uint8_t *)mem.value.ptr;
    size_t out_len = 0u;
    proven_err_t err = rs_usb_encode_packet(
        false, type, id, thdr, data, buf, total, &out_len);
    if (proven_is_ok(err)) {
        err = rs_spice_channel_write_msg(
            &slot->ch, RS_SPICE_MSGC_SPICEVMC_DATA,
            (proven_mem_view_t){ .ptr = buf, .size = out_len },
            proven_net_deadline_in(5000u));
    }
    s->alloc.free_fn(s->alloc.ctx, buf);
    return err;
}

/* A packet whose whole content is `ptr`. */
static proven_err_t rs_usb_reply(rs_win_usb_slot_t *slot, uint32_t type, uint64_t id, const uint8_t *ptr, size_t size) {
    return rs_usb_send_pkt(
        slot, type, id, (proven_mem_view_t){ .ptr = ptr, .size = size }, (proven_mem_view_t){ 0 });
}

/* The buffer of a transfer: zeroed for one from the device, with the guest's bytes for one to it. False when
 * the guest sent too few or there is no memory. `*buf` is null for a transfer without data. */
static bool rs_usb_xfer_buf(proven_allocator_t alloc, bool is_in, size_t len, proven_mem_view_t data, uint8_t **buf) {
    *buf = nullptr;
    if (len == 0u) return true;
    if (!proven_alloc_is_valid(alloc) || (!is_in && data.size < len)) return false;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, len, 16u);
    if (!proven_is_ok(m.err)) return false;
    *buf = (uint8_t *)m.value.ptr;
    if (is_in) memset(*buf, 0, len);
    else memcpy(*buf, data.ptr, len);
    return true;
}

/* Answers a transfer with its header, and the data when it came from the device; frees `buf`. */
static proven_err_t rs_usb_xfer_reply(
    rs_win_usb_slot_t *slot, uint32_t type, uint64_t id, const uint8_t *hdr, size_t hdr_len,
    bool is_in, uint8_t *buf, size_t len) {
    proven_mem_view_t data = { 0 };
    if (is_in && buf != nullptr && len > 0u) data = (proven_mem_view_t){ .ptr = buf, .size = len };
    proven_err_t err = rs_usb_send_pkt(slot, type, id, (proven_mem_view_t){ .ptr = hdr, .size = hdr_len }, data);
    proven_allocator_t alloc = slot->parent->alloc;
    if (buf != nullptr) alloc.free_fn(alloc.ctx, buf);
    return err;
}

static proven_err_t rs_usb_pkt_cb(
    void *vctx,
    uint32_t pkt_type,
    uint64_t pkt_id,
    proven_mem_view_t body) {
    rs_usb_slot_ctx_t *uc = (rs_usb_slot_ctx_t *)vctx;
    rs_win_usb_slot_t *slot = uc->slot;
    proven_allocator_t alloc = slot->parent->alloc;
    bool with_32len = ((uc->peer_caps & (1u << RS_USB_CAP_32BITS_BULK_LENGTH)) != 0u);

    switch (pkt_type) {
    case RS_USB_REDIR_HELLO: {
        char ver[65];
        uint32_t pcaps = 0u;
        if (proven_is_ok(rs_usb_parse_hello(body, ver, sizeof(ver), &pcaps))) {
            uc->peer_caps = pcaps;
            uc->have_hello = true;
            rs_win_log_appendf_utf8("INFO", "[USB#%u] Peer hello: %s (caps=0x%x)",
                                    (unsigned)slot->channel_id, ver, (unsigned)pcaps);
        }
        break;
    }
    case RS_USB_REDIR_CONTROL_PACKET: {
        rs_usb_control_hdr_t h = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_control_hdr(body, &h, &data))) break;
        bool is_in = ((h.requesttype & 0x80u) != 0u);
        uint16_t got = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        uint8_t *buf = nullptr;
        if (uc->dk != nullptr && rs_usb_xfer_buf(alloc, is_in, h.length, data, &buf)) {
            status = rs_win_usbdk_control(
                uc->dk, h.endpoint, h.requesttype, h.request, h.value, h.index, buf, h.length, &got);
        }
        h.status = status;
        h.length = (status == RS_USB_REDIR_SUCCESS) ? got : 0u;
        uint8_t hb[10];
        (void)rs_usb_encode_control_hdr(&h, hb);
        return rs_usb_xfer_reply(slot, pkt_type, pkt_id, hb, sizeof(hb), is_in, buf, h.length);
    }
    case RS_USB_REDIR_BULK_PACKET: {
        rs_usb_bulk_hdr_t h = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_bulk_hdr(body, with_32len, &h, &data))) break;
        bool is_in = ((h.endpoint & 0x80u) != 0u);
        uint32_t got = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        uint8_t *buf = nullptr;
        if (uc->dk != nullptr && h.length <= RS_USB_MAX_PKT_BYTES - 32u &&
            rs_usb_xfer_buf(alloc, is_in, h.length, data, &buf)) {
            status = rs_win_usbdk_pipe_xfer(uc->dk, h.endpoint, RS_USB_EP_TYPE_BULK, buf, h.length, &got);
        }
        h.status = status;
        h.length = (status == RS_USB_REDIR_SUCCESS) ? got : 0u;
        uint8_t hb[10];
        size_t hb_len = 0u;
        (void)rs_usb_encode_bulk_hdr(&h, with_32len, hb, sizeof(hb), &hb_len);
        return rs_usb_xfer_reply(slot, pkt_type, pkt_id, hb, hb_len, is_in, buf, h.length);
    }
    case RS_USB_REDIR_INTERRUPT_PACKET: {
        rs_usb_interrupt_hdr_t h = { 0 };
        proven_mem_view_t data = { 0 };
        if (!proven_is_ok(rs_usb_parse_interrupt_hdr(body, &h, &data))) break;
        bool is_in = ((h.endpoint & 0x80u) != 0u);
        uint32_t got = 0u;
        uint8_t status = RS_USB_REDIR_INVAL;
        uint8_t *buf = nullptr;
        if (uc->dk != nullptr && rs_usb_xfer_buf(alloc, is_in, h.length, data, &buf)) {
            status = rs_win_usbdk_pipe_xfer(uc->dk, h.endpoint, RS_USB_EP_TYPE_INTERRUPT, buf, h.length, &got);
        }
        h.status = status;
        h.length = (status == RS_USB_REDIR_SUCCESS && got <= UINT16_MAX) ? (uint16_t)got : 0u;
        uint8_t hb[4];
        (void)rs_usb_encode_interrupt_hdr(&h, hb);
        return rs_usb_xfer_reply(slot, pkt_type, pkt_id, hb, sizeof(hb), is_in, buf, h.length);
    }
    case RS_USB_REDIR_START_INT_RECV:
    case RS_USB_REDIR_STOP_INT_RECV: {
        uint8_t ep = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t st[2] = { ep, (pkt_type == RS_USB_REDIR_STOP_INT_RECV) ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_INVAL };
        return rs_usb_reply(slot, RS_USB_REDIR_INT_RECV_STATUS, pkt_id, st, sizeof(st));
    }
    case RS_USB_REDIR_START_ISO_STREAM:
    case RS_USB_REDIR_STOP_ISO_STREAM: {
        uint8_t ep = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t st[2] = { ep, (pkt_type == RS_USB_REDIR_STOP_ISO_STREAM) ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_INVAL };
        return rs_usb_reply(slot, RS_USB_REDIR_ISO_STREAM_STATUS, pkt_id, st, sizeof(st));
    }
    case RS_USB_REDIR_ALLOC_BULK_STREAMS:
    case RS_USB_REDIR_FREE_BULK_STREAMS: {
        uint32_t eps = (body.size >= 4u) ? rs_get_u32_le(body.ptr + 0u) : 0u;
        uint32_t nstr = (pkt_type == RS_USB_REDIR_ALLOC_BULK_STREAMS && body.size >= 8u)
            ? rs_get_u32_le(body.ptr + 4u) : 0u;
        uint8_t st[9];
        rs_put_u32_le(st + 0u, eps);
        rs_put_u32_le(st + 4u, nstr);
        st[8] = (pkt_type == RS_USB_REDIR_FREE_BULK_STREAMS) ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_INVAL;
        return rs_usb_reply(slot, RS_USB_REDIR_BULK_STREAMS_STATUS, pkt_id, st, sizeof(st));
    }
    case RS_USB_REDIR_START_BULK_RECV:
    case RS_USB_REDIR_STOP_BULK_RECV: {
        uint32_t sid = (body.size >= 4u) ? rs_get_u32_le(body.ptr + 0u) : 0u;
        uint8_t ep = (pkt_type == RS_USB_REDIR_START_BULK_RECV && body.size >= 9u)
            ? body.ptr[8] : ((pkt_type == RS_USB_REDIR_STOP_BULK_RECV && body.size >= 5u) ? body.ptr[4] : 0u);
        uint8_t st[6];
        rs_put_u32_le(st + 0u, sid);
        st[4] = ep;
        st[5] = (pkt_type == RS_USB_REDIR_STOP_BULK_RECV) ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_INVAL;
        return rs_usb_reply(slot, RS_USB_REDIR_BULK_RECV_STATUS, pkt_id, st, sizeof(st));
    }
    case RS_USB_REDIR_SET_CONFIGURATION: {
        uint8_t cfg = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x00u, 0x09u, cfg, 0u, nullptr, 0u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t cs[2];
        (void)rs_usb_encode_config_status(st, cfg, cs);
        return rs_usb_reply(slot, RS_USB_REDIR_CONFIGURATION_STATUS, pkt_id, cs, sizeof(cs));
    }
    case RS_USB_REDIR_GET_CONFIGURATION: {
        uint8_t cfg = 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x80u, 0x08u, 0u, 0u, &cfg, 1u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t cs[2];
        (void)rs_usb_encode_config_status(st, cfg, cs);
        return rs_usb_reply(slot, RS_USB_REDIR_CONFIGURATION_STATUS, pkt_id, cs, sizeof(cs));
    }
    case RS_USB_REDIR_SET_ALT_SETTING: {
        uint8_t iface = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t alt = (body.size >= 2u) ? body.ptr[1] : 0u;
        uint8_t st = (uc->dk != nullptr && rs_win_usbdk_set_alt(uc->dk, iface, alt))
            ? RS_USB_REDIR_SUCCESS : RS_USB_REDIR_IOERROR;
        uint8_t as[3];
        (void)rs_usb_encode_alt_status(st, iface, alt, as);
        return rs_usb_reply(slot, RS_USB_REDIR_ALT_SETTING_STATUS, pkt_id, as, sizeof(as));
    }
    case RS_USB_REDIR_GET_ALT_SETTING: {
        uint8_t iface = (body.size >= 1u) ? body.ptr[0] : 0u;
        uint8_t alt = 0u;
        uint16_t xl = 0u;
        uint8_t st = (uc->dk != nullptr)
            ? rs_win_usbdk_control(uc->dk, 0u, 0x81u, 0x0au, 0u, iface, &alt, 1u, &xl)
            : RS_USB_REDIR_INVAL;
        uint8_t as[3];
        (void)rs_usb_encode_alt_status(st, iface, alt, as);
        return rs_usb_reply(slot, RS_USB_REDIR_ALT_SETTING_STATUS, pkt_id, as, sizeof(as));
    }
    case RS_USB_REDIR_RESET:
        if (uc->dk != nullptr) (void)rs_win_usbdk_reset(uc->dk);
        break;
    default:
        break;
    }
    return PROVEN_OK;
}

typedef struct {
    rs_usb_parser_t   *parser;
    rs_usb_slot_ctx_t *uctx;
} rs_usb_msg_ctx_t;

static proven_err_t rs_usb_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_usb_msg_ctx_t *u = (rs_usb_msg_ctx_t *)vctx;
    if (sub_type == RS_SPICE_MSG_SPICEVMC_DATA) {
        return rs_usb_parser_feed(u->parser, sub_body, rs_usb_pkt_cb, u->uctx);
    }
    return PROVEN_OK;
}

DWORD WINAPI rs_usb_slot_thread_fn(LPVOID param) {
    rs_win_usb_slot_t *slot = (rs_win_usb_slot_t *)param;
    rs_win_session_t *s = slot->parent;

    rs_usb_parser_t parser;
    rs_usb_parser_init(&parser, s->alloc, false);
    rs_usb_slot_ctx_t uctx = { .slot = slot };

    /* M-32: Omit unimplemented DEVICE_DISCONNECT_ACK capability */
    uint32_t our_caps =
        (1u << RS_USB_CAP_CONNECT_DEVICE_VERSION) |
        (1u << RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE) |
        (1u << RS_USB_CAP_32BITS_BULK_LENGTH);
    uint8_t hbuf[68];
    size_t hlen = 0u;
    proven_err_t usb_err = PROVEN_OK;
    if (proven_is_ok(rs_usb_encode_hello("rubraspice 0.2", our_caps, hbuf, sizeof(hbuf), &hlen))) {
        usb_err = rs_usb_reply(slot, RS_USB_REDIR_HELLO, 0u, hbuf, hlen);
    }

    while (proven_is_ok(usb_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        bool do_detach = false, do_attach = false;
        rs_win_usb_dev_t attach_dev = { 0 };
        EnterCriticalSection(&slot->lock);
        if (slot->cmd_detach) {
            slot->cmd_detach = false;
            do_detach = true;
        }
        if (slot->cmd_attach && uctx.have_hello) {
            slot->cmd_attach = false;
            do_attach = true;
            attach_dev = slot->pending_dev;
        }
        LeaveCriticalSection(&slot->lock);

        if ((do_detach || do_attach) && uctx.dk != nullptr) {
            proven_err_t derr = rs_usb_reply(slot, RS_USB_REDIR_DEVICE_DISCONNECT, 0u, nullptr, 0u);
            rs_win_usbdk_close(uctx.dk);
            uctx.dk = nullptr;
            EnterCriticalSection(&slot->lock);
            slot->attached = false;
            memset(&slot->dev, 0, sizeof(slot->dev));
            LeaveCriticalSection(&slot->lock);
            rs_win_log_appendf_utf8("INFO", "[USB#%u] Detached device", (unsigned)slot->channel_id);
            if (!proven_is_ok(derr)) {
                usb_err = derr;
                break;
            }
        }

        if (do_attach) {
            uint8_t cfg_desc[4096];
            size_t cfg_len = 0u;
            uctx.dk = rs_win_usbdk_open(&attach_dev, cfg_desc, sizeof(cfg_desc), &cfg_len);
            if (uctx.dk != nullptr) {
                rs_usb_iface_info_t ifaces = { 0 };
                rs_usb_ep_info_t eps;
                rs_usb_ep_info_init(&eps);
                if (cfg_len > 0u) {
                    (void)rs_usb_parse_config_desc(
                        (proven_mem_view_t){ .ptr = cfg_desc, .size = cfg_len }, &ifaces, &eps);
                }
                uint8_t ibuf[132], ebuf[160], cbuf[10];
                size_t ilen = 0u, elen = 0u, clen = 0u;
                proven_err_t werr = PROVEN_OK;
                if (proven_is_ok(rs_usb_encode_interface_info(&ifaces, ibuf, sizeof(ibuf), &ilen))) {
                    werr = rs_usb_reply(slot, RS_USB_REDIR_INTERFACE_INFO, 0u, ibuf, ilen);
                }
                if (proven_is_ok(werr)) {
                    bool with_mps = ((uctx.peer_caps & (1u << RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE)) != 0u);
                    if (proven_is_ok(rs_usb_encode_ep_info(&eps, with_mps, ebuf, sizeof(ebuf), &elen))) {
                        werr = rs_usb_reply(slot, RS_USB_REDIR_EP_INFO, 0u, ebuf, elen);
                    }
                }
                if (proven_is_ok(werr)) {
                    rs_usb_dev_connect_t dc = {
                        .speed = attach_dev.speed,
                        .device_class = attach_dev.dev_class,
                        .device_subclass = attach_dev.dev_subclass,
                        .device_protocol = attach_dev.dev_protocol,
                        .vendor_id = attach_dev.vid,
                        .product_id = attach_dev.pid,
                        .device_version_bcd = attach_dev.bcd_device,
                    };
                    bool with_bcd = ((uctx.peer_caps & (1u << RS_USB_CAP_CONNECT_DEVICE_VERSION)) != 0u);
                    if (proven_is_ok(rs_usb_encode_device_connect(&dc, with_bcd, cbuf, sizeof(cbuf), &clen))) {
                        werr = rs_usb_reply(slot, RS_USB_REDIR_DEVICE_CONNECT, 0u, cbuf, clen);
                    }
                }
                if (!proven_is_ok(werr)) {
                    rs_win_usbdk_close(uctx.dk);
                    uctx.dk = nullptr;
                    usb_err = werr;
                    break;
                }
                EnterCriticalSection(&slot->lock);
                slot->attached = true;
                slot->dev = attach_dev;
                LeaveCriticalSection(&slot->lock);
                rs_win_log_appendf_utf8("INFO", "[USB#%u] Redirecting %04x:%04x",
                                        (unsigned)slot->channel_id,
                                        (unsigned)attach_dev.vid, (unsigned)attach_dev.pid);
            } else {
                rs_win_log_appendf_utf8("WARN", "[USB#%u] Failed to open %04x:%04x via UsbDk",
                                        (unsigned)slot->channel_id,
                                        (unsigned)attach_dev.vid, (unsigned)attach_dev.pid);
            }
        }

        rs_spice_msg_hdr_t hdr;
        rs_usb_msg_ctx_t umsg_ctx = { .parser = &parser, .uctx = &uctx };
        usb_err = rs_sess_recv_one(s, &slot->ch, 25u, 15000u, 3000u, rs_usb_sub_cb, &umsg_ctx, &hdr);
    }

    if (!proven_is_ok(usb_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8("WARN", "[USB#%u] Channel closed: %s [%s]",
                                (unsigned)slot->channel_id,
                                proven_err_message(usb_err),
                                proven_err_name(usb_err));
    }

    if (uctx.dk != nullptr) {
        rs_win_usbdk_close(uctx.dk);
        uctx.dk = nullptr;
    }
    EnterCriticalSection(&slot->lock);
    slot->attached = false;
    memset(&slot->dev, 0, sizeof(slot->dev));
    LeaveCriticalSection(&slot->lock);
    rs_usb_parser_destroy(&parser);
    InterlockedExchange(&slot->up, 0);
    return 0u;
}

uint32_t rs_win_session_get_usb_slot_count(rs_win_session_t *s) {
    if (s == nullptr) return 0u;
    uint32_t up_cnt = 0u;
    for (uint32_t i = 0u; i < RS_WIN_MAX_USB_SLOTS; ++i) {
        if (InterlockedCompareExchange(&s->usb_slots[i].up, 0, 0) != 0) ++up_cnt;
    }
    return up_cnt;
}

bool rs_win_session_get_usb_slot_device(
    rs_win_session_t *s,
    uint32_t slot_idx,
    bool *out_attached,
    rs_win_usb_dev_t *out_dev) {
    if (s == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    bool att = s->usb_slots[slot_idx].attached;
    if (out_attached != nullptr) *out_attached = att;
    if (out_dev != nullptr) {
        if (att) *out_dev = s->usb_slots[slot_idx].dev;
        else memset(out_dev, 0, sizeof(*out_dev));
    }
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return InterlockedCompareExchange(&s->usb_slots[slot_idx].up, 0, 0) != 0;
}

bool rs_win_session_usb_attach(
    rs_win_session_t *s,
    uint32_t slot_idx,
    const rs_win_usb_dev_t *dev) {
    if (s == nullptr || dev == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    if (InterlockedCompareExchange(&s->usb_slots[slot_idx].up, 0, 0) == 0) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    s->usb_slots[slot_idx].pending_dev = *dev;
    s->usb_slots[slot_idx].cmd_attach = true;
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return true;
}

bool rs_win_session_usb_detach(rs_win_session_t *s, uint32_t slot_idx) {
    if (s == nullptr || slot_idx >= RS_WIN_MAX_USB_SLOTS) return false;
    if (InterlockedCompareExchange(&s->usb_slots[slot_idx].up, 0, 0) == 0) return false;
    EnterCriticalSection(&s->usb_slots[slot_idx].lock);
    s->usb_slots[slot_idx].cmd_attach = false;
    s->usb_slots[slot_idx].cmd_detach = true;
    LeaveCriticalSection(&s->usb_slots[slot_idx].lock);
    return true;
}

#endif /* _WIN32 */
