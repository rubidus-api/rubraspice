/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SPICE_CONN_H
#define RUBRASPICE_SPICE_CONN_H

#include "proven.h"
#include "proven_crypto.h"
#include "proven_net.h"

#include "rs_sasl.h"
#include "rs_tunnel.h"
#include "rs_spice_proto.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    RS_SPICE_STAGE_NONE = 0,
    RS_SPICE_STAGE_VALIDATE_ARGS,
    RS_SPICE_STAGE_DNS_RESOLVE,
    RS_SPICE_STAGE_TCP_CONNECT,
    RS_SPICE_STAGE_TLS_STORE,
    RS_SPICE_STAGE_TLS_CONFIG,
    RS_SPICE_STAGE_TLS_HANDSHAKE,
    RS_SPICE_STAGE_LINK_SEND,
    RS_SPICE_STAGE_LINK_HEADER,
    RS_SPICE_STAGE_LINK_BODY,
    RS_SPICE_STAGE_LINK_REPLY,
    RS_SPICE_STAGE_AUTH_MECH,
    RS_SPICE_STAGE_AUTH_ENCRYPT,
    RS_SPICE_STAGE_AUTH_SEND,
    RS_SPICE_STAGE_AUTH_RESULT,
    RS_SPICE_STAGE_SASL_MECHLIST,
    RS_SPICE_STAGE_SASL_START,
    RS_SPICE_STAGE_SASL_STEP,
    RS_SPICE_STAGE_SASL_LAYER,
} rs_spice_stage_t;

typedef struct {
    rs_spice_stage_t    stage;
    proven_err_t        err;
    rs_spice_link_err_t link_err;
    uint8_t             channel_type;
    bool                use_tls;
    bool                have_peer_header;
    uint8_t             peer_magic[4];
    uint32_t            peer_major;
    uint32_t            peer_minor;
    uint32_t            peer_body_size;
    uint32_t            peer_common_caps;
    size_t              resolved_addrs;
    char                sasl_mech[32];
} rs_spice_diag_t;

typedef struct {
    proven_u8str_view_t        password;       /* optional; empty allowed only if server accepts */
    proven_u8str_view_t        username;       /* optional SASL username / identity */
    uint32_t                   connection_id;  /* 0 for Main channel; Main session_id for others */
    uint8_t                    channel_type;   /* RS_SPICE_CH_* */
    uint8_t                    channel_id;
    uint32_t                   channel_caps;   /* extra channel caps bitmask */
    size_t                     max_msg_bytes;  /* 0 -> RS_SPICE_DEFAULT_MAX_MSG_BYTES */
    rs_spice_diag_t           *diag;           /* optional failure stage diagnostics */
    proven_allocator_t         alloc;          /* required if sasl_provider is set */
    proven_u8str_view_t        host;           /* target hostname for Kerberos SPN spice/<host> */
    rs_spice_auth_mode_t       auth_mode;      /* AUTO / SPICE / SASL */
    bool                       use_tls;
    bool                       allow_insecure_sasl_plain;
    const rs_sasl_provider_t  *sasl_provider;  /* optional SASL mechanism provider */
} rs_spice_handshake_opts_t;

typedef struct {
    proven_u8str_view_t        host;
    uint16_t                   port;
    proven_u8str_view_t        username;
    proven_u8str_view_t        password;
    uint32_t                   connection_id;
    uint8_t                    channel_type;
    uint8_t                    channel_id;
    uint32_t                   channel_caps;
    uint32_t                   timeout_ms;              /* 0 -> 5000 ms */
    size_t                     max_msg_bytes;           /* 0 -> RS_SPICE_DEFAULT_MAX_MSG_BYTES */
    bool                       use_tls;                 /* must be true unless allow_insecure_plaintext */
    bool                       allow_insecure_plaintext;/* explicit opt-in for non-TLS dev targets */
    proven_mem_view_t          ca_pem;                  /* empty -> system trust store */
    proven_u8str_view_t        tls_hostname;            /* empty -> use host */
    rs_spice_diag_t           *diag;                    /* optional failure stage diagnostics */
    rs_spice_auth_mode_t       auth_mode;
    bool                       allow_insecure_sasl_plain;
    const rs_sasl_provider_t  *sasl_provider;
    rs_tunnel_t               *tunnel;                  /* non-null: connect through it, to tunnel_ip, or to host when that is an IPv4 literal */
    uint32_t                   tunnel_ip;               /* what host resolved to inside the tunnel (host order); 0: not a name */
    /* Non-null: makes the connection instead of TCP to host:port (rs_ws_dial). `use_tls` is then TLS inside it. */
    proven_err_t             (*dial)(void *ctx, proven_net_deadline_t until, proven_transport_t *out);
    void                      *dial_ctx;
} rs_spice_connect_options_t;

typedef struct {
    proven_net_conn_t    tcp;
    proven_transport_t   transport;
    proven_transport_t   tunnel_conn;   /* the plain tunnel connection under `transport`, for shutdown_io */
    proven_cert_store_t *tls_store;
    proven_tls_config_t *tls_config;
    bool                 owns_transport;
    bool                 mini_header;
    uint64_t             tx_serial;
    uint32_t             ack_window;
    uint32_t             ack_count;
    uint32_t             ack_generation;
    uint32_t             common_caps;
    uint32_t             channel_caps;
    uint32_t             connection_id;
    uint8_t              channel_type;
    uint8_t              channel_id;
    size_t               max_msg_bytes;
    char                 auth_mech[32];
    uint32_t             auth_ssf;
    _Atomic uint64_t     rx_bytes;
    _Atomic uint64_t     tx_bytes;
    _Atomic uint64_t     rx_msgs;
    _Atomic uint64_t     tx_msgs;
} rs_spice_channel_t;

typedef struct {
    bool     initialized;
    uint64_t last_ms;
    uint64_t last_rx;
    uint64_t last_tx;
    uint64_t rx_bps;
    uint64_t tx_bps;
} rs_bw_meter_t;

/**
 * @brief Read exactly `len` bytes from `t` (handling split reads) until `until`.
 */
[[nodiscard]] proven_err_t rs_read_exact(
    proven_transport_t t,
    uint8_t *dst,
    size_t len,
    proven_net_deadline_t until);

/**
 * @brief Write all `len` bytes to `t` until `until`.
 */
[[nodiscard]] proven_err_t rs_write_all(
    proven_transport_t t,
    const uint8_t *src,
    size_t len,
    proven_net_deadline_t until);

/**
 * @brief Encode a SpiceLinkHeader + SpiceLinkMess into caller buffer `out` (`out_cap >= 38`).
 */
[[nodiscard]] proven_err_t rs_spice_link_encode_mess(
    uint32_t connection_id,
    uint8_t channel_type,
    uint8_t channel_id,
    uint32_t common_caps,
    const uint32_t *channel_caps,
    uint32_t num_channel_caps,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len);

/**
 * @brief Validate and decode a complete SpiceLinkHeader + SpiceLinkReply buffer.
 */
[[nodiscard]] proven_err_t rs_spice_link_decode_reply(
    proven_mem_view_t frame,
    rs_spice_link_reply_t *out);

/**
 * @brief Perform RedLink + RSA-OAEP-SHA1 SPICE authentication over an open transport.
 *
 * Caller retains ownership of `t` (`out->owns_transport = false`).
 */
[[nodiscard]] proven_err_t rs_spice_channel_handshake_transport(
    proven_transport_t t,
    const rs_spice_handshake_opts_t *opts,
    proven_net_deadline_t until,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err);

/**
 * @brief Connect TCP (+ mandatory TLS unless `allow_insecure_plaintext`) and complete SPICE RedLink auth.
 */
[[nodiscard]] proven_err_t rs_spice_channel_connect(
    proven_allocator_t alloc,
    const rs_spice_connect_options_t *opts,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err);

/**
 * @brief Close transport/TLS resources owned by `ch`. Safe on zero-initialized channels.
 */
void rs_spice_channel_close(rs_spice_channel_t *ch);

/**
 * @brief Half/full-close the underlying socket descriptor to unblock pending I/O before thread join.
 *        Does not mutate `*ch` or close the descriptor (`rs_spice_channel_close` still runs after join).
 */
void rs_spice_channel_shutdown_io(const rs_spice_channel_t *ch);

/**
 * @brief Read one SPICE message (mini or full header) and enforce `max_msg_bytes` before allocating.
 *
 * Caller must free `out_body->ptr` with `alloc.free_fn(alloc.ctx, out_body->ptr)`
 * when `out_body->size > 0`. Automatically sends SPICE_MSGC_ACK when `ack_window` is reached.
 */
[[nodiscard]] proven_err_t rs_spice_channel_read_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    proven_net_deadline_t until,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body);

/**
 * @brief Non-destructive poll for one SPICE message: waits up to `poll_timeout_ms` for the
 *        first header byte. Returns PROVEN_ERR_AGAIN when idle (0 bytes arrived within
 *        `poll_timeout_ms`, leaving stream framing intact). Once >= 1 byte arrives, finishes
 *        reading the full message within `io_timeout_ms` (returning PROVEN_ERR_TIMEOUT on
 *        mid-message timeout, which is fatal to stream framing).
 */
[[nodiscard]] proven_err_t rs_spice_channel_poll_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    uint32_t poll_timeout_ms,
    uint32_t io_timeout_ms,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body);

typedef proven_err_t (*rs_spice_submsg_cb_t)(
    void *ctx,
    uint16_t sub_type,
    proven_mem_view_t sub_body);

/**
 * @brief Parse and dispatch a SpiceMsgList (`type == RS_SPICE_MSG_LIST`) compound message.
 */
[[nodiscard]] proven_err_t rs_spice_dispatch_msg_list(
    proven_mem_view_t list_body,
    rs_spice_submsg_cb_t cb,
    void *ctx);

/**
 * @brief Write one SPICE message (mini or full header depending on negotiated caps).
 */
[[nodiscard]] proven_err_t rs_spice_channel_write_msg(
    rs_spice_channel_t *ch,
    uint16_t type,
    proven_mem_view_t body,
    proven_net_deadline_t until);

/**
 * @brief Handle common SPICE server messages (SET_ACK, PING, DISCONNECTING, NOTIFY).
 */
[[nodiscard]] proven_err_t rs_spice_channel_handle_common(
    rs_spice_channel_t *ch,
    const rs_spice_msg_hdr_t *hdr,
    proven_mem_view_t body,
    proven_net_deadline_t until,
    bool *out_handled);

/**
 * @brief Dispatch one received SPICE message (unwrapping depth-1 RS_SPICE_MSG_LIST)
 *        while running rs_spice_channel_handle_common() on every sub-message.
 */
[[nodiscard]] proven_err_t rs_spice_channel_dispatch_msg(
    rs_spice_channel_t *ch,
    const rs_spice_msg_hdr_t *hdr,
    proven_mem_view_t body,
    proven_net_deadline_t common_until,
    rs_spice_submsg_cb_t cb,
    void *ctx);

/**
 * @brief Parse SPICE_MSG_MAIN_INIT (32 bytes).
 */
[[nodiscard]] proven_err_t rs_spice_parse_main_init(
    proven_mem_view_t body,
    rs_spice_main_init_t *out);

/**
 * @brief Parse SPICE_MSG_MAIN_CHANNELS_LIST (`num_of_channels` + `(type, id)` pairs).
 */
[[nodiscard]] proven_err_t rs_spice_parse_channels_list(
    proven_mem_view_t body,
    rs_spice_channel_id_t *out_list,
    size_t cap,
    size_t *out_count);

/**
 * @brief Bit mask of the channel types in a parsed CHANNELS_LIST
 *        (bit `type` set for every type below 32).
 */
[[nodiscard]] uint32_t rs_spice_channel_type_mask(
    const rs_spice_channel_id_t *list,
    size_t count);

/**
 * @brief Whether an optional channel is worth linking.
 *
 * True when no CHANNELS_LIST arrived (unknown: try it) or the list has the
 * type. A server closes the link of a type it does not have, which otherwise
 * shows up only as a bare EOF in the log.
 */
[[nodiscard]] bool rs_spice_channel_offered(bool have_list, uint32_t type_mask, uint8_t type);

/**
 * @brief Send SPICE_MSGC_MAIN_ATTACH_CHANNELS.
 */
[[nodiscard]] proven_err_t rs_spice_main_send_attach_channels(
    rs_spice_channel_t *ch,
    proven_net_deadline_t until);

/**
 * @brief Send SPICE_MSGC_DISPLAY_INIT (14 bytes).
 */
[[nodiscard]] proven_err_t rs_spice_display_send_init(
    rs_spice_channel_t *ch,
    uint8_t pixmap_cache_id,
    int64_t pixmap_cache_size,
    uint8_t glz_dict_id,
    int32_t glz_dict_window_size,
    proven_net_deadline_t until);

/**
 * @brief Send SPICE_MSGC_DISPLAY_PREFERRED_COMPRESSION (1 byte).
 */
[[nodiscard]] proven_err_t rs_spice_display_send_preferred_compression(
    rs_spice_channel_t *ch,
    uint8_t image_compression,
    proven_net_deadline_t until);

/**
 * @brief Human-readable SPICE channel name (e.g., "Main", "Display", "Cursor", "Inputs").
 */
const char *rs_spice_channel_name(uint8_t ch_type);

/**
 * @brief Symbolic name of a SpiceLinkErr code (e.g., "NEED_SECURED", "PERMISSION_DENIED").
 */
const char *rs_spice_link_err_name(rs_spice_link_err_t lerr);

/**
 * @brief Human-readable connection/handshake stage label.
 */
const char *rs_spice_stage_name(rs_spice_stage_t stage);

/**
 * @brief Symbolic SPICE message name for logging/diagnostics.
 */
const char *rs_spice_msg_name(uint8_t ch_type, uint16_t msg_type);

/**
 * @brief Symbolic SPICE image encoding name (BITMAP, QUIC, LZ_RGB, ...).
 */
const char *rs_spice_image_type_name(uint8_t img_type);

/**
 * @brief Send SPICE_MSGC_DISPLAY_PREFERRED_VIDEO_CODEC_TYPE
 *        (u8 count + one u8 codec type each, most preferred first).
 */
[[nodiscard]] proven_err_t rs_spice_display_send_preferred_video_codecs(
    rs_spice_channel_t *ch,
    const uint8_t *codecs,
    size_t count,
    proven_net_deadline_t until);

/* `report`: rs_stream_report_encode. */
[[nodiscard]] proven_err_t rs_spice_display_send_stream_report(
    rs_spice_channel_t *ch,
    const uint8_t report[32],
    proven_net_deadline_t until);

/**
 * @brief Encode the PREFERRED_VIDEO_CODEC_TYPE body; returns bytes written,
 *        or 0 when `count` is 0, above 255, or does not fit.
 */
[[nodiscard]] size_t rs_spice_encode_preferred_video_codecs(
    const uint8_t *codecs,
    size_t count,
    uint8_t *out,
    size_t cap);

/**
 * @brief Format a stage-accurate diagnostic message explaining where and why a connect/handshake failed.
 */
void rs_spice_format_diag(
    const rs_spice_diag_t *diag,
    const char *host,
    uint16_t port,
    char *out,
    size_t out_cap);

void rs_spice_channel_get_stats(
    const rs_spice_channel_t *ch,
    uint64_t *rx_bytes,
    uint64_t *tx_bytes,
    uint64_t *rx_msgs,
    uint64_t *tx_msgs);

void rs_bw_meter_init(rs_bw_meter_t *m);
void rs_bw_meter_sample(
    rs_bw_meter_t *m,
    uint64_t now_ms,
    uint64_t total_rx,
    uint64_t total_tx,
    uint64_t *out_rx_bps,
    uint64_t *out_tx_bps);

void rs_format_bytes(uint64_t bytes, char *out, size_t cap);
void rs_format_rate(uint64_t bps, char *out, size_t cap);

#endif /* RUBRASPICE_SPICE_CONN_H */
