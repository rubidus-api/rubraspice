/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_VDAGENT_H
#define RUBRASPICE_VDAGENT_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_VD_AGENT_PROTOCOL       = 1u,
    RS_VD_AGENT_MAX_DATA_SIZE  = 2048u,
    RS_VD_AGENT_MSG_HDR_SIZE   = 20u,
    RS_VD_AGENT_MAX_CHUNK_BODY = RS_VD_AGENT_MAX_DATA_SIZE,
    RS_VD_AGENT_MAX_MSG_BYTES  = (16u * 1024u * 1024u),
    RS_VD_AGENT_MAX_MONITORS   = 4u,
};

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    int32_t  x;
    int32_t  y;
} rs_vdagent_mon_cfg_t;

/* VDAgentMessage types */
enum {
    RS_VD_AGENT_MOUSE_STATE           = 1u,
    RS_VD_AGENT_MONITORS_CONFIG       = 2u,
    RS_VD_AGENT_REPLY                 = 3u,
    RS_VD_AGENT_CLIPBOARD             = 4u,
    RS_VD_AGENT_DISPLAY_CONFIG        = 5u,
    RS_VD_AGENT_ANNOUNCE_CAPABILITIES = 6u,
    RS_VD_AGENT_CLIPBOARD_GRAB        = 7u,
    RS_VD_AGENT_CLIPBOARD_REQUEST     = 8u,
    RS_VD_AGENT_CLIPBOARD_RELEASE     = 9u,
    RS_VD_AGENT_FILE_XFER_START       = 10u,
    RS_VD_AGENT_FILE_XFER_STATUS      = 11u,
    RS_VD_AGENT_FILE_XFER_DATA        = 12u,
    RS_VD_AGENT_CLIENT_DISCONNECTED   = 13u,
    RS_VD_AGENT_MAX_CLIPBOARD         = 14u,
};

/* VDAgentCapabilities bits */
enum {
    RS_VD_AGENT_CAP_MOUSE_STATE         = 0u,
    RS_VD_AGENT_CAP_MONITORS_CONFIG     = 1u,
    RS_VD_AGENT_CAP_REPLY               = 2u,
    RS_VD_AGENT_CAP_CLIPBOARD           = 3u,
    RS_VD_AGENT_CAP_DISPLAY_CONFIG      = 4u,
    RS_VD_AGENT_CAP_CLIPBOARD_BY_DEMAND = 5u,
    RS_VD_AGENT_CAP_CLIPBOARD_SELECTION = 6u,
    RS_VD_AGENT_CAP_SPARSE_MONITORS_CONFIG = 7u,
    RS_VD_AGENT_CAP_GUEST_LINEEND_LF    = 8u,
    RS_VD_AGENT_CAP_GUEST_LINEEND_CRLF  = 9u,
    RS_VD_AGENT_CAP_MAX_CLIPBOARD       = 10u,
    RS_VD_AGENT_CAP_AUDIO_VOLUME_SYNC   = 11u,
    RS_VD_AGENT_CAP_MONITORS_CONFIG_POSITION = 12u,
    RS_VD_AGENT_CAP_FILE_XFER_DISABLED  = 13u,
    RS_VD_AGENT_CAP_FILE_XFER_DETAILED_ERRORS = 14u,
    RS_VD_AGENT_CAP_GRAPHICS_DEVICE_INFO = 15u,
    RS_VD_AGENT_CAP_CLIPBOARD_NO_RELEASE_ON_REGRAB = 16u,
    RS_VD_AGENT_CAP_CLIPBOARD_GRAB_SERIAL = 17u,
    RS_VD_AGENT_CAP_END                 = 18u,
};

/* Clipboard formats and selections */
enum {
    RS_VD_AGENT_CLIPBOARD_NONE      = 0u,
    RS_VD_AGENT_CLIPBOARD_UTF8_TEXT = 1u,
    RS_VD_AGENT_CLIPBOARD_IMAGE_PNG = 2u,
    RS_VD_AGENT_CLIPBOARD_IMAGE_BMP = 3u,
    RS_VD_AGENT_CLIPBOARD_IMAGE_TIFF = 4u,
    RS_VD_AGENT_CLIPBOARD_IMAGE_JPG = 5u,
};

enum {
    RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD = 0u,
    RS_VD_AGENT_CLIPBOARD_SELECTION_PRIMARY   = 1u,
    RS_VD_AGENT_CLIPBOARD_SELECTION_SECONDARY = 2u,
};

enum {
    RS_VD_AGENT_CONFIG_MONITORS_FLAG_USE_POS = (1u << 0),
};

/* File transfer status codes */
enum {
    RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA         = 0u,
    RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED             = 1u,
    RS_VD_AGENT_FILE_XFER_STATUS_ERROR                 = 2u,
    RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS               = 3u,
    RS_VD_AGENT_FILE_XFER_STATUS_NOT_ENOUGH_SPACE      = 4u,
    RS_VD_AGENT_FILE_XFER_STATUS_SESSION_LOCKED        = 5u,
    RS_VD_AGENT_FILE_XFER_STATUS_VDAGENT_NOT_CONNECTED = 6u,
    RS_VD_AGENT_FILE_XFER_STATUS_DISABLED              = 7u,
};

typedef struct {
    uint8_t            hdr_buf[RS_VD_AGENT_MSG_HDR_SIZE];
    size_t             hdr_have;
    bool               in_msg;
    bool               corrupt;
    size_t             skip_remaining;
    uint32_t           cur_type;
    uint64_t           cur_opaque;
    uint32_t           cur_size;
    uint8_t           *cur_buf;
    size_t             cur_have;
} rs_vdagent_rx_port_t;

typedef struct {
    proven_allocator_t   alloc;
    size_t               max_msg_bytes;
    rs_vdagent_rx_port_t stream;
} rs_vdagent_rx_t;

typedef proven_err_t (*rs_vdagent_msg_cb_t)(
    void *ctx,
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload);

typedef proven_err_t (*rs_vdagent_chunk_cb_t)(
    void *ctx,
    proven_mem_view_t chunk_frame);

void rs_vdagent_rx_init(rs_vdagent_rx_t *rx, proven_allocator_t alloc, size_t max_msg_bytes);
void rs_vdagent_rx_reset(rs_vdagent_rx_t *rx);
void rs_vdagent_rx_destroy(rs_vdagent_rx_t *rx);

[[nodiscard]] proven_err_t rs_vdagent_rx_feed(
    rs_vdagent_rx_t *rx,
    proven_mem_view_t main_agent_data_body,
    rs_vdagent_msg_cb_t cb,
    void *cb_ctx);

[[nodiscard]] proven_err_t rs_vdagent_chunk_message(
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload,
    rs_vdagent_chunk_cb_t cb,
    void *cb_ctx);

bool rs_vdagent_caps_has(const uint32_t *caps, size_t cap_words, uint32_t bit);
void rs_vdagent_caps_set(uint32_t *caps, size_t cap_words, uint32_t bit);

[[nodiscard]] proven_err_t rs_vdagent_encode_announce_caps(
    bool request,
    uint32_t caps_word0,
    uint8_t out[8]);
[[nodiscard]] proven_err_t rs_vdagent_parse_announce_caps(
    proven_mem_view_t payload,
    bool *out_request,
    uint32_t *out_caps0);
[[nodiscard]] proven_err_t rs_vdagent_parse_announce_caps_ex(
    proven_mem_view_t payload,
    bool *out_request,
    uint32_t *out_caps,
    size_t caps_cap,
    size_t *out_words);
[[nodiscard]] proven_err_t rs_vdagent_encode_max_clipboard(
    int32_t max_bytes,
    uint8_t out[4]);
[[nodiscard]] proven_err_t rs_vdagent_parse_max_clipboard(
    proven_mem_view_t payload,
    int32_t *out_max_bytes);

[[nodiscard]] proven_err_t rs_vdagent_encode_monitors_config(
    uint32_t width,
    uint32_t height,
    uint32_t depth,
    int32_t x,
    int32_t y,
    uint8_t out[28]);
[[nodiscard]] proven_err_t rs_vdagent_parse_monitors_config(
    proven_mem_view_t payload,
    uint32_t *out_num,
    uint32_t *out_flags,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_depth,
    int32_t *out_x,
    int32_t *out_y);

[[nodiscard]] proven_err_t rs_vdagent_encode_monitors_config_multi(
    const rs_vdagent_mon_cfg_t *mons,
    size_t count,
    uint32_t flags,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vdagent_parse_monitors_config_multi(
    proven_mem_view_t payload,
    rs_vdagent_mon_cfg_t *out_mons,
    size_t cap,
    size_t *out_count,
    uint32_t *out_flags);

[[nodiscard]] proven_err_t rs_vdagent_encode_clipboard_grab(
    bool has_selection,
    uint8_t selection,
    const uint32_t *types,
    size_t num_types,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len);
[[nodiscard]] proven_err_t rs_vdagent_parse_clipboard_grab(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_types,
    size_t types_cap,
    size_t *out_num_types);
[[nodiscard]] proven_err_t rs_vdagent_clipboard_grab_has_type(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t target_type,
    bool *out_found);

[[nodiscard]] proven_err_t rs_vdagent_encode_clipboard_request(
    bool has_selection,
    uint8_t selection,
    uint32_t type,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len);
[[nodiscard]] proven_err_t rs_vdagent_parse_clipboard_request(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_type);

[[nodiscard]] proven_err_t rs_vdagent_encode_clipboard_release(
    bool has_selection,
    uint8_t selection,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vdagent_encode_clipboard_data(
    bool has_selection,
    uint8_t selection,
    uint32_t type,
    proven_mem_view_t data,
    proven_allocator_t alloc,
    proven_mem_t *out_buf);
[[nodiscard]] proven_err_t rs_vdagent_parse_clipboard_data(
    bool has_selection,
    proven_mem_view_t payload,
    uint8_t *out_selection,
    uint32_t *out_type,
    proven_mem_view_t *out_data);

[[nodiscard]] proven_err_t rs_vdagent_encode_file_xfer_start(
    uint32_t id,
    const char *filename_utf8,
    uint64_t file_size,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len);
[[nodiscard]] proven_err_t rs_vdagent_parse_file_xfer_start(
    proven_mem_view_t payload,
    uint32_t *out_id,
    char *out_name,
    size_t name_cap,
    uint64_t *out_size);

[[nodiscard]] proven_err_t rs_vdagent_encode_file_xfer_status(
    uint32_t id,
    uint32_t result,
    uint8_t out[8]);
[[nodiscard]] proven_err_t rs_vdagent_parse_file_xfer_status(
    proven_mem_view_t payload,
    uint32_t *out_id,
    uint32_t *out_result);

[[nodiscard]] proven_err_t rs_vdagent_encode_file_xfer_data(
    uint32_t id,
    proven_mem_view_t data,
    proven_allocator_t alloc,
    proven_mem_t *out_buf);
[[nodiscard]] proven_err_t rs_vdagent_parse_file_xfer_data(
    proven_mem_view_t payload,
    uint32_t *out_id,
    proven_mem_view_t *out_data);

[[nodiscard]] proven_err_t rs_vdagent_sanitize_filename(
    proven_u8str_view_t raw,
    char *out,
    size_t cap);

[[nodiscard]] proven_err_t rs_vdagent_normalize_line_endings(
    proven_allocator_t alloc,
    proven_u8str_view_t in,
    bool to_crlf,
    proven_u8str_t *out);

const char *rs_vdagent_xfer_status_name(uint32_t status);

#endif /* RUBRASPICE_VDAGENT_H */
