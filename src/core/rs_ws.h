/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WS_H
#define RUBRASPICE_WS_H

/* SPICE over WebSocket, as websockify serves it: the byte stream in binary messages, subprotocol
 * `binary`, one WebSocket per SPICE channel. Single-threaded: a transport made here must not be read
 * and written from two threads at once (reading answers pings). */

#include "proven.h"
#include "proven_net.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    proven_allocator_t   alloc;
    char                 url[1024];
    char                 origin[320];
    bool                 tls;
    proven_cert_store_t *store;
    proven_tls_config_t *tls_config;
    uint32_t             timeout_ms;
    uint16_t             http_status;   /* of the last dial: 101 when it worked, 0: no answer */
} rs_ws_t;

/* True for a URL this takes: ws:// or wss://, a host, no user info and no fragment. */
bool rs_ws_url_ok(proven_u8str_view_t url, bool *tls);

/* `ca_pem` empty: the system trust store (wss only). `w` must outlive every transport it dials.
 * Safe to destroy after a failure and when zeroed. */
[[nodiscard]] proven_err_t rs_ws_init(
    rs_ws_t *w, proven_allocator_t alloc, proven_u8str_view_t url, proven_mem_view_t ca_pem, uint32_t timeout_ms);
void rs_ws_destroy(rs_ws_t *w);

/* A `dial` for rs_spice_connect_options_t; `ctx` is the rs_ws_t. */
[[nodiscard]] proven_err_t rs_ws_dial(void *ctx, proven_net_deadline_t until, proven_transport_t *out);

/* An open WebSocket as a byte stream; owns `conn` when it succeeds. */
[[nodiscard]] proven_err_t rs_ws_transport(proven_allocator_t alloc, proven_ws_conn_t *conn, proven_transport_t *out);

#endif /* RUBRASPICE_WS_H */
