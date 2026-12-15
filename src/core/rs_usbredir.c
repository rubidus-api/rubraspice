/* SPDX-License-Identifier: MIT */
#include "rs_usbredir.h"

#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

void rs_usb_parser_init(rs_usb_parser_t *p, proven_allocator_t alloc, bool use_64bit_ids) {
    if (p == nullptr) return;
    memset(p, 0, sizeof(*p));
    p->alloc = alloc;
    p->use_64bit_ids = use_64bit_ids;
}

void rs_usb_parser_set_64bit_ids(rs_usb_parser_t *p, bool use_64bit_ids) {
    if (p == nullptr) return;
    p->use_64bit_ids = use_64bit_ids;
}

void rs_usb_parser_reset(rs_usb_parser_t *p) {
    if (p == nullptr) return;
    p->hdr_have = 0u;
    p->cur_type = 0u;
    p->cur_id = 0u;
    p->expected_len = 0u;
    p->payload_have = 0u;
}

void rs_usb_parser_destroy(rs_usb_parser_t *p) {
    if (p == nullptr) return;
    if (p->payload != nullptr && p->alloc.free_fn != nullptr) {
        p->alloc.free_fn(p->alloc.ctx, p->payload);
    }
    memset(p, 0, sizeof(*p));
}

proven_err_t rs_usb_parser_feed(
    rs_usb_parser_t *p,
    proven_mem_view_t chunk,
    rs_usb_pkt_cb_t cb,
    void *cb_ctx) {
    if (p == nullptr || cb == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (chunk.size > 0u && chunk.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    size_t pos = 0u;
    while (pos < chunk.size) {
        size_t hdr_bytes = p->use_64bit_ids ? RS_USB_HDR64_BYTES : RS_USB_HDR32_BYTES;
        if (p->hdr_have < hdr_bytes) {
            size_t need = hdr_bytes - p->hdr_have;
            size_t avail = chunk.size - pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(p->hdr + p->hdr_have, chunk.ptr + pos, take);
            p->hdr_have += take;
            pos += take;
            if (p->hdr_have < hdr_bytes) break;

            p->cur_type = rs_get_u32_le(p->hdr + 0u);
            p->expected_len = rs_get_u32_le(p->hdr + 4u);
            p->cur_id = p->use_64bit_ids
                ? rs_get_u64_le(p->hdr + 8u)
                : (uint64_t)rs_get_u32_le(p->hdr + 8u);
            p->payload_have = 0u;

            if (p->expected_len > RS_USB_MAX_PKT_BYTES) {
                rs_usb_parser_reset(p);
                return PROVEN_ERR_OUT_OF_BOUNDS;
            }
            if (p->expected_len == 0u) {
                proven_err_t cerr = cb(
                    cb_ctx, p->cur_type, p->cur_id,
                    (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
                rs_usb_parser_reset(p);
                if (!proven_is_ok(cerr)) return cerr;
                continue;
            }
            if ((size_t)p->expected_len > p->payload_cap) {
                if (p->alloc.alloc_fn == nullptr) {
                    rs_usb_parser_reset(p);
                    return PROVEN_ERR_INVALID_ARG;
                }
                size_t new_cap = (size_t)p->expected_len;
                if (new_cap < 4096u) new_cap = 4096u;
                proven_result_mem_mut_t mem = p->alloc.alloc_fn(p->alloc.ctx, new_cap, 16u);
                if (!proven_is_ok(mem.err)) {
                    rs_usb_parser_reset(p);
                    return mem.err;
                }
                if (p->payload != nullptr && p->alloc.free_fn != nullptr) {
                    p->alloc.free_fn(p->alloc.ctx, p->payload);
                }
                p->payload = mem.value.ptr;
                p->payload_cap = new_cap;
            }
        }

        size_t need = (size_t)p->expected_len - p->payload_have;
        size_t avail = chunk.size - pos;
        size_t take = (avail < need) ? avail : need;
        if (take > 0u) {
            memcpy(p->payload + p->payload_have, chunk.ptr + pos, take);
            p->payload_have += take;
            pos += take;
        }
        if (p->payload_have == (size_t)p->expected_len) {
            proven_err_t cerr = cb(
                cb_ctx, p->cur_type, p->cur_id,
                (proven_mem_view_t){ .ptr = p->payload, .size = (size_t)p->expected_len });
            rs_usb_parser_reset(p);
            if (!proven_is_ok(cerr)) return cerr;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_packet(
    bool use_64bit_ids,
    uint32_t type,
    uint64_t id,
    proven_mem_view_t type_hdr,
    proven_mem_view_t data,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if ((type_hdr.size > 0u && type_hdr.ptr == nullptr) ||
        (data.size > 0u && data.ptr == nullptr)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (type_hdr.size > RS_USB_MAX_PKT_BYTES || data.size > RS_USB_MAX_PKT_BYTES - type_hdr.size) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    size_t hdr_bytes = use_64bit_ids ? RS_USB_HDR64_BYTES : RS_USB_HDR32_BYTES;
    size_t body_len = type_hdr.size + data.size;
    size_t total = hdr_bytes + body_len;
    if (cap < total) return PROVEN_ERR_OUT_OF_BOUNDS;

    rs_put_u32_le(out + 0u, type);
    rs_put_u32_le(out + 4u, (uint32_t)body_len);
    if (use_64bit_ids) {
        rs_put_u64_le(out + 8u, id);
    } else {
        rs_put_u32_le(out + 8u, (uint32_t)id);
    }
    if (type_hdr.size > 0u) memcpy(out + hdr_bytes, type_hdr.ptr, type_hdr.size);
    if (data.size > 0u) memcpy(out + hdr_bytes + type_hdr.size, data.ptr, data.size);
    *out_len = total;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_hello(
    const char *version_str,
    uint32_t caps0,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (cap < 68u) return PROVEN_ERR_OUT_OF_BOUNDS;
    memset(out, 0, 64u);
    if (version_str != nullptr) {
        size_t slen = strlen(version_str);
        if (slen > 63u) slen = 63u;
        if (slen > 0u) memcpy(out, version_str, slen);
    }
    rs_put_u32_le(out + 64u, caps0);
    *out_len = 68u;
    return PROVEN_OK;
}

proven_err_t rs_usb_parse_hello(
    proven_mem_view_t body,
    char *out_version,
    size_t ver_cap,
    uint32_t *out_caps0) {
    if (body.ptr == nullptr || body.size < 64u) return PROVEN_ERR_INVALID_FORMAT;
    if (out_version != nullptr && ver_cap > 0u) {
        size_t n = 0u;
        while (n < 64u && body.ptr[n] != 0u) ++n;
        if (n >= ver_cap) n = ver_cap - 1u;
        if (n > 0u) memcpy(out_version, body.ptr, n);
        out_version[n] = '\0';
    }
    if (out_caps0 != nullptr) {
        *out_caps0 = (body.size >= 68u) ? rs_get_u32_le(body.ptr + 64u) : 0u;
    }
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_device_connect(
    const rs_usb_dev_connect_t *dc,
    bool with_bcd,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (dc == nullptr || out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = with_bcd ? 10u : 8u;
    if (cap < need) return PROVEN_ERR_OUT_OF_BOUNDS;
    out[0] = dc->speed;
    out[1] = dc->device_class;
    out[2] = dc->device_subclass;
    out[3] = dc->device_protocol;
    rs_put_u16_le(out + 4u, dc->vendor_id);
    rs_put_u16_le(out + 6u, dc->product_id);
    if (with_bcd) {
        rs_put_u16_le(out + 8u, dc->device_version_bcd);
    }
    *out_len = need;
    return PROVEN_OK;
}

void rs_usb_ep_info_init(rs_usb_ep_info_t *ep) {
    if (ep == nullptr) return;
    memset(ep, 0, sizeof(*ep));
    memset(ep->type, RS_USB_EP_TYPE_INVALID, sizeof(ep->type));
}

proven_err_t rs_usb_parse_config_desc(
    proven_mem_view_t cfg_desc,
    rs_usb_iface_info_t *out_ifaces,
    rs_usb_ep_info_t *out_eps) {
    if (out_ifaces == nullptr || out_eps == nullptr) return PROVEN_ERR_INVALID_ARG;
    memset(out_ifaces, 0, sizeof(*out_ifaces));
    rs_usb_ep_info_init(out_eps);
    out_eps->type[0] = RS_USB_EP_TYPE_CONTROL;
    out_eps->max_packet_size[0] = 64u;
    out_eps->type[16] = RS_USB_EP_TYPE_CONTROL;
    out_eps->max_packet_size[16] = 64u;

    if (cfg_desc.size == 0u || cfg_desc.ptr == nullptr) return PROVEN_ERR_INVALID_FORMAT;

    uint8_t cur_iface = 0u;
    uint8_t cur_alt = 0u;
    size_t pos = 0u;
    while (pos + 2u <= cfg_desc.size) {
        uint8_t blen = cfg_desc.ptr[pos];
        uint8_t btype = cfg_desc.ptr[pos + 1u];
        if (blen < 2u || pos + blen > cfg_desc.size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        if (btype == 4u && blen >= 9u) {
            /* Interface descriptor: [2]=bInterfaceNumber [3]=bAlternateSetting [5..7]=class/sub/proto */
            cur_iface = cfg_desc.ptr[pos + 2u];
            cur_alt = cfg_desc.ptr[pos + 3u];
            if (cur_alt == 0u && out_ifaces->interface_count < RS_USB_MAX_IFACES) {
                uint32_t idx = out_ifaces->interface_count++;
                out_ifaces->interface_num[idx] = cur_iface;
                out_ifaces->interface_class[idx] = cfg_desc.ptr[pos + 5u];
                out_ifaces->interface_subclass[idx] = cfg_desc.ptr[pos + 6u];
                out_ifaces->interface_protocol[idx] = cfg_desc.ptr[pos + 7u];
            }
        } else if (btype == 5u && blen >= 7u && cur_alt == 0u) {
            /* Endpoint descriptor: [2]=bEndpointAddress [3]=bmAttributes [4..5]=wMaxPacketSize [6]=bInterval */
            uint8_t ep_addr = cfg_desc.ptr[pos + 2u];
            uint8_t ep_num = (uint8_t)(ep_addr & 0x0fu);
            uint32_t slot = ((ep_addr & 0x80u) != 0u ? 16u : 0u) + (uint32_t)ep_num;
            if (slot < RS_USB_MAX_EPS) {
                out_eps->type[slot] = (uint8_t)(cfg_desc.ptr[pos + 3u] & 0x03u);
                out_eps->interval[slot] = cfg_desc.ptr[pos + 6u];
                out_eps->interface_num[slot] = cur_iface;
                uint16_t raw_mps = rs_get_u16_le(cfg_desc.ptr + pos + 4u);
                uint32_t mps_base = (uint32_t)(raw_mps & 0x07ffu);
                uint32_t mult = 1u + (uint32_t)((raw_mps >> 11) & 0x03u);
                uint32_t eff = mps_base * mult;
                if (eff > 65535u) eff = 65535u;
                out_eps->max_packet_size[slot] = (uint16_t)eff;
            }
        }
        pos += blen;
    }
    if (pos != cfg_desc.size) return PROVEN_ERR_INVALID_FORMAT;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_interface_info(
    const rs_usb_iface_info_t *ifaces,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (ifaces == nullptr || out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (ifaces->interface_count > RS_USB_MAX_IFACES) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (cap < 132u) return PROVEN_ERR_OUT_OF_BOUNDS;
    rs_put_u32_le(out + 0u, ifaces->interface_count);
    memcpy(out + 4u, ifaces->interface_num, 32u);
    memcpy(out + 36u, ifaces->interface_class, 32u);
    memcpy(out + 68u, ifaces->interface_subclass, 32u);
    memcpy(out + 100u, ifaces->interface_protocol, 32u);
    *out_len = 132u;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_ep_info(
    const rs_usb_ep_info_t *eps,
    bool with_max_pkt,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (eps == nullptr || out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = with_max_pkt ? 160u : 96u;
    if (cap < need) return PROVEN_ERR_OUT_OF_BOUNDS;
    memcpy(out + 0u, eps->type, 32u);
    memcpy(out + 32u, eps->interval, 32u);
    memcpy(out + 64u, eps->interface_num, 32u);
    if (with_max_pkt) {
        for (size_t i = 0u; i < 32u; ++i) {
            rs_put_u16_le(out + 96u + i * 2u, eps->max_packet_size[i]);
        }
    }
    *out_len = need;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_control_hdr(const rs_usb_control_hdr_t *h, uint8_t out[10]) {
    if (h == nullptr || out == nullptr) return PROVEN_ERR_INVALID_ARG;
    out[0] = h->endpoint;
    out[1] = h->request;
    out[2] = h->requesttype;
    out[3] = h->status;
    rs_put_u16_le(out + 4u, h->value);
    rs_put_u16_le(out + 6u, h->index);
    rs_put_u16_le(out + 8u, h->length);
    return PROVEN_OK;
}

proven_err_t rs_usb_parse_control_hdr(
    proven_mem_view_t body,
    rs_usb_control_hdr_t *out_h,
    proven_mem_view_t *out_data) {
    if (out_h == nullptr || out_data == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (body.ptr == nullptr || body.size < 10u) return PROVEN_ERR_INVALID_FORMAT;
    out_h->endpoint = body.ptr[0];
    out_h->request = body.ptr[1];
    out_h->requesttype = body.ptr[2];
    out_h->status = body.ptr[3];
    out_h->value = rs_get_u16_le(body.ptr + 4u);
    out_h->index = rs_get_u16_le(body.ptr + 6u);
    out_h->length = rs_get_u16_le(body.ptr + 8u);
    out_data->ptr = (body.size > 10u) ? (body.ptr + 10u) : nullptr;
    out_data->size = body.size - 10u;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_bulk_hdr(
    const rs_usb_bulk_hdr_t *h,
    bool with_32bit_len,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (h == nullptr || out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = with_32bit_len ? 10u : 8u;
    if (cap < need) return PROVEN_ERR_OUT_OF_BOUNDS;
    out[0] = h->endpoint;
    out[1] = h->status;
    rs_put_u16_le(out + 2u, (uint16_t)(h->length & 0xffffu));
    rs_put_u32_le(out + 4u, h->stream_id);
    if (with_32bit_len) {
        rs_put_u16_le(out + 8u, (uint16_t)(h->length >> 16));
    }
    *out_len = need;
    return PROVEN_OK;
}

proven_err_t rs_usb_parse_bulk_hdr(
    proven_mem_view_t body,
    bool with_32bit_len,
    rs_usb_bulk_hdr_t *out_h,
    proven_mem_view_t *out_data) {
    if (out_h == nullptr || out_data == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = with_32bit_len ? 10u : 8u;
    if (body.ptr == nullptr || body.size < need) return PROVEN_ERR_INVALID_FORMAT;
    out_h->endpoint = body.ptr[0];
    out_h->status = body.ptr[1];
    uint32_t lo = (uint32_t)rs_get_u16_le(body.ptr + 2u);
    out_h->stream_id = rs_get_u32_le(body.ptr + 4u);
    uint32_t hi = with_32bit_len ? (uint32_t)rs_get_u16_le(body.ptr + 8u) : 0u;
    out_h->length = (hi << 16) | lo;
    out_data->ptr = (body.size > need) ? (body.ptr + need) : nullptr;
    out_data->size = body.size - need;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_interrupt_hdr(const rs_usb_interrupt_hdr_t *h, uint8_t out[4]) {
    if (h == nullptr || out == nullptr) return PROVEN_ERR_INVALID_ARG;
    out[0] = h->endpoint;
    out[1] = h->status;
    rs_put_u16_le(out + 2u, h->length);
    return PROVEN_OK;
}

proven_err_t rs_usb_parse_interrupt_hdr(
    proven_mem_view_t body,
    rs_usb_interrupt_hdr_t *out_h,
    proven_mem_view_t *out_data) {
    if (out_h == nullptr || out_data == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (body.ptr == nullptr || body.size < 4u) return PROVEN_ERR_INVALID_FORMAT;
    out_h->endpoint = body.ptr[0];
    out_h->status = body.ptr[1];
    out_h->length = rs_get_u16_le(body.ptr + 2u);
    out_data->ptr = (body.size > 4u) ? (body.ptr + 4u) : nullptr;
    out_data->size = body.size - 4u;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_config_status(uint8_t status, uint8_t configuration, uint8_t out[2]) {
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    out[0] = status;
    out[1] = configuration;
    return PROVEN_OK;
}

proven_err_t rs_usb_encode_alt_status(uint8_t status, uint8_t interface_num, uint8_t alt, uint8_t out[3]) {
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    out[0] = status;
    out[1] = interface_num;
    out[2] = alt;
    return PROVEN_OK;
}
