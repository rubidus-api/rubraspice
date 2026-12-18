/* SPDX-License-Identifier: MIT */
/* rs_wg_link: the WireGuard session (rs_wg) over a UDP socket, as the packet link of an
 * rs_tunnel (plan wg-tunnel P1, D11).
 *
 * Datagrams are taken only from the configured endpoint (no roaming as initiator), and a
 * decrypted packet only when its source is inside AllowedIPs (cryptokey routing). The UDP socket
 * is a client socket on an ephemeral port: nothing listens for anyone else.
 *
 * Threads: rs_tunnel calls send_fn from any thread and recv_fn from its own thread; the link
 * locks its rs_wg state itself. rs_wg_link_handshake() runs before rs_tunnel_start(). */
#ifndef RS_WG_LINK_H
#define RS_WG_LINK_H

#include "proven.h"
#include "proven_net.h"

#include "rs_tunnel.h"
#include "rs_wg.h"
#include "rs_wg_conf.h"

typedef struct rs_wg_link rs_wg_link_t;

/* Seconds; used when the .conf sets no PersistentKeepalive (D13). */
#define RS_WG_LINK_DEFAULT_KEEPALIVE 25u

/* Called without the link's lock, from the thread that saw the event. `msg` names no key. */
typedef void (*rs_wg_link_log_fn)(void *ctx, const char *level, const char *msg);

typedef struct {
    const rs_wg_conf_t *conf;             /* copied; the caller wipes its own */
    proven_net_addr_t endpoint;           /* the peer, resolved */
    rs_wg_link_log_fn log;                /* may be null */
    void *log_ctx;
    rs_wg_env_t env;                      /* zero: rs_wg_env_system() */
    uint32_t loss_permille;               /* test only: drop this share of datagrams both ways */
} rs_wg_link_options_t;

typedef struct {
    rs_wg_stats_t wg;
    uint64_t foreign;                     /* datagrams from another address than the endpoint */
    uint64_t not_allowed;                 /* decrypted packets with a source outside AllowedIPs */
    uint64_t udp_errors;                  /* send or receive failures */
    uint64_t lost;                        /* test loss */
    int64_t last_rtt_ns;                  /* initiation to response, last handshake */
    bool ready;
    uint32_t keepalive_s;                 /* keepalive interval in use: the .conf value or the floor (D13) */
} rs_wg_link_stats_t;

[[nodiscard]] proven_err_t rs_wg_link_open(proven_allocator_t alloc, const rs_wg_link_options_t *o,
                                           rs_wg_link_t **out);

/* Starts the first handshake and waits for it. PROVEN_ERR_TIMEOUT at the deadline,
 * PROVEN_ERR_CANCELLED when `cancelled` says so (polled every 50 ms; may be null). */
[[nodiscard]] proven_err_t rs_wg_link_handshake(rs_wg_link_t *l, proven_net_deadline_t until,
                                                bool (*cancelled)(void *ctx), void *cancel_ctx);

[[nodiscard]] rs_tunnel_link_t rs_wg_link_as_tunnel(rs_wg_link_t *l);

void rs_wg_link_stats(rs_wg_link_t *l, rs_wg_link_stats_t *out);

/* Closes the socket and wipes every key. After rs_tunnel_stop() when a tunnel used it. */
void rs_wg_link_close(rs_wg_link_t *l);

#endif /* RS_WG_LINK_H */
