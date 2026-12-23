/* SPDX-License-Identifier: MIT */
/* rs_tunnel: TCP connections carried as IPv4 packets over a packet link (plan wg-tunnel P3, D11).
 *
 * One thread per tunnel receives packets from the link and runs rs_utcp's timers; every
 * connection is a proven_transport_t, so TLS and the SPICE link run over it unchanged. The link
 * is the WireGuard session in production (rs_wg, P1) and an in-memory pair in tests.
 *
 * Nothing here listens: only packets of connections this side opened are taken (R5.3). */
#ifndef RS_TUNNEL_H
#define RS_TUNNEL_H

#include "proven.h"
#include "proven_net.h"

#include "rs_utcp.h"

#include <stddef.h>
#include <stdint.h>

/* A packet link. send_fn takes one IPv4 packet and must not block for long (it is called with
 * the tunnel lock held); a packet it cannot send is lost, as on any link. recv_fn waits until
 * `until` for one packet: its length, or PROVEN_ERR_TIMEOUT when none came. */
typedef struct {
    void *ctx;
    proven_err_t (*send_fn)(void *ctx, const uint8_t *pkt, size_t len);
    proven_result_size_t (*recv_fn)(void *ctx, uint8_t *buf, size_t cap, proven_net_deadline_t until);
} rs_tunnel_link_t;

typedef struct rs_tunnel rs_tunnel_t;

/* Starts the tunnel thread. local_ip in host order (the interface Address of the profile);
 * mtu 576..1500. The link must outlive rs_tunnel_stop(). */
[[nodiscard]] proven_err_t rs_tunnel_start(proven_allocator_t alloc, uint32_t local_ip, uint16_t mtu,
                                           rs_tunnel_link_t link, rs_tunnel_t **out);

/* Stops the thread and resets the connections still open. Transports still open fail from
 * then on; the memory goes when the last of them is closed. */
void rs_tunnel_stop(rs_tunnel_t *t);

/* Opens a TCP connection through the tunnel. PROVEN_ERR_REFUSED, PROVEN_ERR_TIMEOUT (the
 * deadline or the SYN retries), PROVEN_ERR_RESET, PROVEN_ERR_LIMIT when every connection slot
 * is busy, PROVEN_ERR_INVALID_STATE after rs_tunnel_stop(). On success `*out` owns the
 * connection: close it with proven_transport_close(); its shutdown wakes every blocked read
 * and write of it with PROVEN_ERR_EOF / PROVEN_ERR_RESET (rs_spice_channel_shutdown_io). */
[[nodiscard]] proven_err_t rs_tunnel_dial(rs_tunnel_t *t, uint32_t ip, uint16_t port, proven_net_deadline_t until,
                                          proven_transport_t *out);

/* The IPv4 addresses (host order) of `name`, asked of `servers` in turn over TCP inside the tunnel, never
 * of the PC's own resolver. Each server gets a few seconds. PROVEN_ERR_NOT_FOUND as rs_dns_answer (the
 * first server that knows decides); otherwise the last server's error. `cancelled` may be null. */
[[nodiscard]] proven_err_t rs_tunnel_resolve(rs_tunnel_t *t, const uint32_t *servers, size_t server_count, uint16_t port,
                                             proven_u8str_view_t name, bool (*cancelled)(void *ctx), void *ctx,
                                             uint32_t *ips, size_t cap, size_t *count);

/* A dotted-quad IPv4 literal to host order; PROVEN_ERR_UNSUPPORTED or _INVALID_FORMAT for anything else. */
[[nodiscard]] proven_err_t rs_tunnel_parse_ipv4(proven_u8str_view_t host, uint32_t *out);

/* A copy of the TCP counters. */
void rs_tunnel_stats(rs_tunnel_t *t, rs_utcp_stats_t *out);

#endif /* RS_TUNNEL_H */
