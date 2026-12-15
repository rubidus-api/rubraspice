/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_USBREDIR_H
#define RUBRASPICE_USBREDIR_H

#include "proven/allocator.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_USB_MAX_IFACES    = 32u,
    RS_USB_MAX_EPS       = 32u,
    RS_USB_HDR32_BYTES   = 12u,
    RS_USB_HDR64_BYTES   = 16u,
    RS_USB_MAX_PKT_BYTES = (1024u * 1024u),
};

typedef enum {
    RS_USB_REDIR_HELLO                = 0u,
    RS_USB_REDIR_DEVICE_CONNECT       = 1u,
    RS_USB_REDIR_DEVICE_DISCONNECT    = 2u,
    RS_USB_REDIR_RESET                = 3u,
    RS_USB_REDIR_INTERFACE_INFO       = 4u,
    RS_USB_REDIR_EP_INFO              = 5u,
    RS_USB_REDIR_SET_CONFIGURATION    = 6u,
    RS_USB_REDIR_GET_CONFIGURATION    = 7u,
    RS_USB_REDIR_CONFIGURATION_STATUS = 8u,
    RS_USB_REDIR_SET_ALT_SETTING      = 9u,
    RS_USB_REDIR_GET_ALT_SETTING      = 10u,
    RS_USB_REDIR_ALT_SETTING_STATUS   = 11u,
    RS_USB_REDIR_START_ISO_STREAM     = 12u,
    RS_USB_REDIR_STOP_ISO_STREAM      = 13u,
    RS_USB_REDIR_ISO_STREAM_STATUS    = 14u,
    RS_USB_REDIR_START_INT_RECV       = 15u,
    RS_USB_REDIR_STOP_INT_RECV        = 16u,
    RS_USB_REDIR_INT_RECV_STATUS      = 17u,
    RS_USB_REDIR_ALLOC_BULK_STREAMS   = 18u,
    RS_USB_REDIR_FREE_BULK_STREAMS    = 19u,
    RS_USB_REDIR_BULK_STREAMS_STATUS  = 20u,
    RS_USB_REDIR_CANCEL_DATA_PACKET   = 21u,
    RS_USB_REDIR_FILTER_REJECT        = 22u,
    RS_USB_REDIR_FILTER_FILTER        = 23u,
    RS_USB_REDIR_DEVICE_DISCONNECT_ACK = 24u,
    RS_USB_REDIR_START_BULK_RECV      = 25u,
    RS_USB_REDIR_STOP_BULK_RECV       = 26u,
    RS_USB_REDIR_BULK_RECV_STATUS     = 27u,
    RS_USB_REDIR_CONTROL_PACKET       = 100u,
    RS_USB_REDIR_BULK_PACKET          = 101u,
    RS_USB_REDIR_ISO_PACKET           = 102u,
    RS_USB_REDIR_INTERRUPT_PACKET     = 103u,
    RS_USB_REDIR_BUFFERED_BULK_PACKET = 104u,
} rs_usb_pkt_type_t;

enum {
    RS_USB_REDIR_SUCCESS   = 0u,
    RS_USB_REDIR_CANCELLED = 1u,
    RS_USB_REDIR_INVAL     = 2u,
    RS_USB_REDIR_IOERROR   = 3u,
    RS_USB_REDIR_STALL     = 4u,
    RS_USB_REDIR_TIMEOUT   = 5u,
    RS_USB_REDIR_BABBLE    = 6u,
};

enum {
    RS_USB_REDIR_SPEED_LOW     = 0u,
    RS_USB_REDIR_SPEED_FULL    = 1u,
    RS_USB_REDIR_SPEED_HIGH    = 2u,
    RS_USB_REDIR_SPEED_SUPER   = 3u,
    RS_USB_REDIR_SPEED_UNKNOWN = 255u,
};

enum {
    RS_USB_CAP_BULK_STREAMS           = 0u,
    RS_USB_CAP_CONNECT_DEVICE_VERSION = 1u,
    RS_USB_CAP_FILTER                 = 2u,
    RS_USB_CAP_DEVICE_DISCONNECT_ACK  = 3u,
    RS_USB_CAP_EP_INFO_MAX_PACKET_SIZE = 4u,
    RS_USB_CAP_64BITS_IDS             = 5u,
    RS_USB_CAP_32BITS_BULK_LENGTH     = 6u,
    RS_USB_CAP_BULK_RECEIVING         = 7u,
};

enum {
    RS_USB_EP_TYPE_CONTROL   = 0u,
    RS_USB_EP_TYPE_ISO       = 1u,
    RS_USB_EP_TYPE_BULK      = 2u,
    RS_USB_EP_TYPE_INTERRUPT = 3u,
    RS_USB_EP_TYPE_INVALID   = 255u,
};

typedef struct {
    uint8_t  speed;
    uint8_t  device_class;
    uint8_t  device_subclass;
    uint8_t  device_protocol;
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t device_version_bcd;
} rs_usb_dev_connect_t;

typedef struct {
    uint32_t interface_count;
    uint8_t  interface_num[RS_USB_MAX_IFACES];
    uint8_t  interface_class[RS_USB_MAX_IFACES];
    uint8_t  interface_subclass[RS_USB_MAX_IFACES];
    uint8_t  interface_protocol[RS_USB_MAX_IFACES];
} rs_usb_iface_info_t;

typedef struct {
    uint8_t  type[RS_USB_MAX_EPS];
    uint8_t  interval[RS_USB_MAX_EPS];
    uint8_t  interface_num[RS_USB_MAX_EPS];
    uint16_t max_packet_size[RS_USB_MAX_EPS];
} rs_usb_ep_info_t;

typedef struct {
    uint8_t  endpoint;
    uint8_t  request;
    uint8_t  requesttype;
    uint8_t  status;
    uint16_t value;
    uint16_t index;
    uint16_t length;
} rs_usb_control_hdr_t;

typedef struct {
    uint8_t  endpoint;
    uint8_t  status;
    uint32_t length;
    uint32_t stream_id;
} rs_usb_bulk_hdr_t;

typedef struct {
    uint8_t  endpoint;
    uint8_t  status;
    uint16_t length;
} rs_usb_interrupt_hdr_t;

typedef proven_err_t (*rs_usb_pkt_cb_t)(
    void *ctx,
    uint32_t pkt_type,
    uint64_t pkt_id,
    proven_mem_view_t body);

typedef struct {
    proven_allocator_t alloc;
    bool               use_64bit_ids;
    uint8_t            hdr[RS_USB_HDR64_BYTES];
    size_t             hdr_have;
    uint32_t           cur_type;
    uint64_t           cur_id;
    uint32_t           expected_len;
    uint8_t           *payload;
    size_t             payload_cap;
    size_t             payload_have;
} rs_usb_parser_t;

void rs_usb_parser_init(rs_usb_parser_t *p, proven_allocator_t alloc, bool use_64bit_ids);
void rs_usb_parser_set_64bit_ids(rs_usb_parser_t *p, bool use_64bit_ids);
void rs_usb_parser_reset(rs_usb_parser_t *p);
void rs_usb_parser_destroy(rs_usb_parser_t *p);

[[nodiscard]] proven_err_t rs_usb_parser_feed(
    rs_usb_parser_t *p,
    proven_mem_view_t chunk,
    rs_usb_pkt_cb_t cb,
    void *cb_ctx);

[[nodiscard]] proven_err_t rs_usb_encode_packet(
    bool use_64bit_ids,
    uint32_t type,
    uint64_t id,
    proven_mem_view_t type_hdr,
    proven_mem_view_t data,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_usb_encode_hello(
    const char *version_str,
    uint32_t caps0,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_usb_parse_hello(
    proven_mem_view_t body,
    char *out_version,
    size_t ver_cap,
    uint32_t *out_caps0);

[[nodiscard]] proven_err_t rs_usb_encode_device_connect(
    const rs_usb_dev_connect_t *dc,
    bool with_bcd,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

void rs_usb_ep_info_init(rs_usb_ep_info_t *ep);

[[nodiscard]] proven_err_t rs_usb_parse_config_desc(
    proven_mem_view_t cfg_desc,
    rs_usb_iface_info_t *out_ifaces,
    rs_usb_ep_info_t *out_eps);

[[nodiscard]] proven_err_t rs_usb_encode_interface_info(
    const rs_usb_iface_info_t *ifaces,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_usb_encode_ep_info(
    const rs_usb_ep_info_t *eps,
    bool with_max_pkt,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_usb_encode_control_hdr(
    const rs_usb_control_hdr_t *h,
    uint8_t out[10]);

[[nodiscard]] proven_err_t rs_usb_parse_control_hdr(
    proven_mem_view_t body,
    rs_usb_control_hdr_t *out_h,
    proven_mem_view_t *out_data);

[[nodiscard]] proven_err_t rs_usb_encode_bulk_hdr(
    const rs_usb_bulk_hdr_t *h,
    bool with_32bit_len,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_usb_parse_bulk_hdr(
    proven_mem_view_t body,
    bool with_32bit_len,
    rs_usb_bulk_hdr_t *out_h,
    proven_mem_view_t *out_data);

[[nodiscard]] proven_err_t rs_usb_encode_interrupt_hdr(
    const rs_usb_interrupt_hdr_t *h,
    uint8_t out[4]);

[[nodiscard]] proven_err_t rs_usb_parse_interrupt_hdr(
    proven_mem_view_t body,
    rs_usb_interrupt_hdr_t *out_h,
    proven_mem_view_t *out_data);

[[nodiscard]] proven_err_t rs_usb_encode_config_status(
    uint8_t status,
    uint8_t configuration,
    uint8_t out[2]);

[[nodiscard]] proven_err_t rs_usb_encode_alt_status(
    uint8_t status,
    uint8_t interface_num,
    uint8_t alt,
    uint8_t out[3]);

#endif /* RUBRASPICE_USBREDIR_H */
