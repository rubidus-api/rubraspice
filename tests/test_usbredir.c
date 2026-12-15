/* SPDX-License-Identifier: MIT */
#include "test_usbredir.h"

#include "proven.h"
#include "rs_usbredir.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

typedef struct {
    uint32_t last_type;
    uint64_t last_id;
    uint8_t  last_body[512];
    size_t   last_len;
    size_t   pkt_count;
} test_usb_cap_t;

static proven_err_t test_usb_pkt_cb(
    void *ctx,
    uint32_t pkt_type,
    uint64_t pkt_id,
    proven_mem_view_t body) {
    test_usb_cap_t *c = (test_usb_cap_t *)ctx;
    c->last_type = pkt_type;
    c->last_id = pkt_id;
    c->last_len = body.size;
    ++c->pkt_count;
    if (body.size > 0u && body.size <= sizeof(c->last_body)) {
        memcpy(c->last_body, body.ptr, body.size);
    }
    return PROVEN_OK;
}

static int test_usb_hello_and_connect(void) {
    ASSERT_TRUE(RS_USB_CAP_BULK_STREAMS == 0u);
    ASSERT_TRUE(RS_USB_CAP_CONNECT_DEVICE_VERSION == 1u);
    ASSERT_TRUE(RS_USB_CAP_FILTER == 2u);
    ASSERT_TRUE(RS_USB_CAP_DEVICE_DISCONNECT_ACK == 3u);
    ASSERT_TRUE(RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE == 4u);
    ASSERT_TRUE(RS_USB_CAP_64BITS_IDS == 5u);
    ASSERT_TRUE(RS_USB_CAP_32BITS_BULK_LENGTH == 6u);
    ASSERT_TRUE(RS_USB_CAP_BULK_RECEIVING == 7u);

    uint8_t hb[68];
    size_t hlen = 0u;
    uint32_t caps = (1u << RS_USB_CAP_CONNECT_DEVICE_VERSION) | (1u << RS_USB_CAP_32BITS_BULK_LENGTH);
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_hello("rubraspice 0.1", caps, hb, sizeof(hb), &hlen)));
    ASSERT_TRUE(hlen == 68u);

    char ver[65];
    uint32_t pcaps = 0u;
    ASSERT_TRUE(proven_is_ok(rs_usb_parse_hello(
        (proven_mem_view_t){ .ptr = hb, .size = hlen }, ver, sizeof(ver), &pcaps)));
    ASSERT_TRUE(strcmp(ver, "rubraspice 0.1") == 0);
    ASSERT_TRUE(pcaps == caps);

    rs_usb_dev_connect_t dc = {
        .speed = RS_USB_REDIR_SPEED_HIGH,
        .device_class = 0x08u,
        .device_subclass = 0x06u,
        .device_protocol = 0x50u,
        .vendor_id = 0x1234u,
        .product_id = 0x5678u,
        .device_version_bcd = 0x0210u,
    };
    uint8_t cbuf[16];
    size_t clen = 0u;
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_device_connect(&dc, false, cbuf, sizeof(cbuf), &clen)));
    ASSERT_TRUE(clen == 8u);
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_device_connect(&dc, true, cbuf, sizeof(cbuf), &clen)));
    ASSERT_TRUE(clen == 10u);
    ASSERT_TRUE(rs_get_u16_le(cbuf + 4u) == 0x1234u);
    ASSERT_TRUE(rs_get_u16_le(cbuf + 6u) == 0x5678u);
    ASSERT_TRUE(rs_get_u16_le(cbuf + 8u) == 0x0210u);
    return 0;
}

static int test_usb_config_desc_parse(void) {
    /* Config descriptor (9B) + Interface 0 (MSC 08/06/50, 9B) + Bulk OUT 0x02 (7B) + Bulk IN 0x81 (7B) */
    static const uint8_t k_cfg[] = {
        9u, 2u, 32u, 0u, 1u, 1u, 0u, 0x80u, 50u,
        9u, 4u, 0u, 0u, 2u, 0x08u, 0x06u, 0x50u, 0u,
        7u, 5u, 0x02u, 0x02u, 0x00u, 0x02u, 0u,
        7u, 5u, 0x81u, 0x02u, 0x00u, 0x02u, 0u,
    };
    rs_usb_iface_info_t ifaces;
    rs_usb_ep_info_t eps;
    ASSERT_TRUE(proven_is_ok(rs_usb_parse_config_desc(
        (proven_mem_view_t){ .ptr = k_cfg, .size = sizeof(k_cfg) }, &ifaces, &eps)));
    ASSERT_TRUE(ifaces.interface_count == 1u);
    ASSERT_TRUE(ifaces.interface_num[0] == 0u &&
                ifaces.interface_class[0] == 0x08u &&
                ifaces.interface_subclass[0] == 0x06u &&
                ifaces.interface_protocol[0] == 0x50u);
    ASSERT_TRUE(eps.type[0] == RS_USB_EP_TYPE_CONTROL && eps.max_packet_size[0] == 64u);
    ASSERT_TRUE(eps.type[16] == RS_USB_EP_TYPE_CONTROL && eps.max_packet_size[16] == 64u);
    ASSERT_TRUE(eps.type[2] == RS_USB_EP_TYPE_BULK && eps.max_packet_size[2] == 512u);
    ASSERT_TRUE(eps.type[16u + 1u] == RS_USB_EP_TYPE_BULK && eps.max_packet_size[16u + 1u] == 512u);
    ASSERT_TRUE(eps.type[5] == RS_USB_EP_TYPE_INVALID);

    /* HS high-bandwidth ISO endpoint (0x1400 = 1024 * 3 = 3072) + trailing garbage rejection */
    static const uint8_t k_hb_cfg[] = {
        9u, 2u, 25u, 0u, 1u, 1u, 0u, 0x80u, 50u,
        9u, 4u, 0u, 0u, 1u, 0x0eu, 0x02u, 0x00u, 0u,
        7u, 5u, 0x83u, 0x01u, 0x00u, 0x14u, 1u,
    };
    ASSERT_TRUE(proven_is_ok(rs_usb_parse_config_desc(
        (proven_mem_view_t){ .ptr = k_hb_cfg, .size = sizeof(k_hb_cfg) }, &ifaces, &eps)));
    ASSERT_TRUE(eps.max_packet_size[16u + 3u] == 3072u);

    uint8_t bad_tail[sizeof(k_cfg) + 1u];
    memcpy(bad_tail, k_cfg, sizeof(k_cfg));
    bad_tail[sizeof(k_cfg)] = 0x55u;
    ASSERT_TRUE(rs_usb_parse_config_desc(
        (proven_mem_view_t){ .ptr = bad_tail, .size = sizeof(bad_tail) }, &ifaces, &eps) == PROVEN_ERR_INVALID_FORMAT);

    uint8_t ibuf[132], ebuf[160];
    size_t ilen = 0u, elen = 0u;
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_interface_info(&ifaces, ibuf, sizeof(ibuf), &ilen)));
    ASSERT_TRUE(ilen == 132u && rs_get_u32_le(ibuf) == 1u);
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_ep_info(&eps, true, ebuf, sizeof(ebuf), &elen)));
    ASSERT_TRUE(elen == 160u && rs_get_u16_le(ebuf + 96u + 2u * 2u) == 512u);
    return 0;
}

static int test_usb_packets_and_stream_parser(void) {
    /* Control header + data round-trip */
    rs_usb_control_hdr_t ch = {
        .endpoint = 0u, .request = 6u, .requesttype = 0x80u, .status = RS_USB_REDIR_SUCCESS,
        .value = 0x0100u, .index = 0u, .length = 4u,
    };
    uint8_t ch_raw[10];
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_control_hdr(&ch, ch_raw)));

    uint8_t wire[64];
    size_t wlen = 0u;
    static const uint8_t k_pl[] = { 18u, 1u, 0u, 2u };
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_packet(
        false, RS_USB_REDIR_CONTROL_PACKET, 99u,
        (proven_mem_view_t){ .ptr = ch_raw, .size = sizeof(ch_raw) },
        (proven_mem_view_t){ .ptr = k_pl, .size = sizeof(k_pl) },
        wire, sizeof(wire), &wlen)));

    /* Feed 1 byte at a time through 32-bit-ID streaming parser */
    rs_usb_parser_t p32;
    rs_usb_parser_init(&p32, proven_heap_allocator(), false);
    test_usb_cap_t cap = { 0 };
    for (size_t i = 0u; i < wlen; ++i) {
        ASSERT_TRUE(proven_is_ok(rs_usb_parser_feed(
            &p32, (proven_mem_view_t){ .ptr = &wire[i], .size = 1u },
            test_usb_pkt_cb, &cap)));
    }
    rs_usb_parser_destroy(&p32);
    ASSERT_TRUE(cap.pkt_count == 1u && cap.last_type == RS_USB_REDIR_CONTROL_PACKET && cap.last_id == 99u);

    rs_usb_control_hdr_t ch2 = { 0 };
    proven_mem_view_t d2 = { 0 };
    ASSERT_TRUE(proven_is_ok(rs_usb_parse_control_hdr(
        (proven_mem_view_t){ .ptr = cap.last_body, .size = cap.last_len }, &ch2, &d2)));
    ASSERT_TRUE(ch2.request == 6u && ch2.value == 0x0100u && d2.size == 4u && d2.ptr[0] == 18u);

    /* Bulk 32-bit length > 64 KiB + 64-bit ID streaming parser */
    rs_usb_bulk_hdr_t bh = {
        .endpoint = 0x81u, .status = RS_USB_REDIR_SUCCESS, .length = 0x00031234u, .stream_id = 7u,
    };
    uint8_t bh_raw[10];
    size_t bhlen = 0u;
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_bulk_hdr(&bh, true, bh_raw, sizeof(bh_raw), &bhlen)));
    ASSERT_TRUE(bhlen == 10u);

    uint8_t wire64[64];
    size_t w64len = 0u;
    ASSERT_TRUE(proven_is_ok(rs_usb_encode_packet(
        true, RS_USB_REDIR_BULK_PACKET, 0x100000042ULL,
        (proven_mem_view_t){ .ptr = bh_raw, .size = bhlen },
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
        wire64, sizeof(wire64), &w64len)));
    ASSERT_TRUE(rs_get_u32_le(wire64 + 0u) == RS_USB_REDIR_BULK_PACKET);
    ASSERT_TRUE(rs_get_u32_le(wire64 + 4u) == 10u);
    ASSERT_TRUE(rs_get_u64_le(wire64 + 8u) == 0x100000042ULL);

    rs_usb_parser_t p64;
    rs_usb_parser_init(&p64, proven_heap_allocator(), true);
    memset(&cap, 0, sizeof(cap));
    for (size_t i = 0u; i < w64len; ++i) {
        ASSERT_TRUE(proven_is_ok(rs_usb_parser_feed(
            &p64, (proven_mem_view_t){ .ptr = &wire64[i], .size = 1u },
            test_usb_pkt_cb, &cap)));
    }
    rs_usb_parser_destroy(&p64);
    ASSERT_TRUE(cap.pkt_count == 1u && cap.last_id == 0x100000042ULL);

    rs_usb_bulk_hdr_t bh2 = { 0 };
    ASSERT_TRUE(proven_is_ok(rs_usb_parse_bulk_hdr(
        (proven_mem_view_t){ .ptr = cap.last_body, .size = cap.last_len }, true, &bh2, &d2)));
    ASSERT_TRUE(bh2.endpoint == 0x81u && bh2.length == 0x00031234u && bh2.stream_id == 7u);

    /* Reject oversized length header before allocating */
    uint8_t bad_hdr[12];
    rs_put_u32_le(bad_hdr + 0u, RS_USB_REDIR_BULK_PACKET);
    rs_put_u32_le(bad_hdr + 4u, RS_USB_MAX_PKT_BYTES + 1u);
    rs_put_u32_le(bad_hdr + 8u, 1u);
    rs_usb_parser_t pbad;
    rs_usb_parser_init(&pbad, proven_heap_allocator(), false);
    ASSERT_TRUE(!proven_is_ok(rs_usb_parser_feed(
        &pbad, (proven_mem_view_t){ .ptr = bad_hdr, .size = sizeof(bad_hdr) },
        test_usb_pkt_cb, &cap)));
    rs_usb_parser_destroy(&pbad);

    /* Zero/null allocator resets parser safely and does not crash on subsequent feed */
    rs_usb_parser_t pnull;
    rs_usb_parser_init(&pnull, (proven_allocator_t){ 0 }, false);
    ASSERT_TRUE(rs_usb_parser_feed(
        &pnull, (proven_mem_view_t){ .ptr = wire, .size = wlen },
        test_usb_pkt_cb, &cap) == PROVEN_ERR_INVALID_ARG);
    ASSERT_TRUE(pnull.hdr_have == 0u);
    ASSERT_TRUE(rs_usb_parser_feed(
        &pnull, (proven_mem_view_t){ .ptr = wire, .size = wlen },
        test_usb_pkt_cb, &cap) == PROVEN_ERR_INVALID_ARG);
    rs_usb_parser_destroy(&pnull);
    return 0;
}

int test_usbredir_run_all(void) {
    if (test_usb_hello_and_connect() != 0) return 1;
    if (test_usb_config_desc_parse() != 0) return 1;
    if (test_usb_packets_and_stream_parser() != 0) return 1;
    printf("rubraspice test_usbredir: all usbredir wire and descriptor tests passed\n");
    return 0;
}
