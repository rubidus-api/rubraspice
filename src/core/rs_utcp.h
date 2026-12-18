/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_UTCP_H
#define RUBRASPICE_UTCP_H

/* A minimal TCP/IPv4 *client* for the built-in WireGuard tunnel (plan wg-tunnel, D11).
 *
 * Sans-I/O: the caller feeds received IPv4 packets with rs_utcp_input(), takes packets to send
 * with rs_utcp_output() until it returns 0, and calls rs_utcp_output() again by
 * rs_utcp_next_timer(). Time is milliseconds from any fixed origin. No allocation: the caller
 * owns the (large) rs_utcp_t. Not thread-safe; one owner thread.
 *
 * Scope, on purpose: active open only (no listen), no forwarding, no ICMP, no IP fragments
 * (sent with DF; fragments received are dropped), IPv4 only. Packets that do not belong to an
 * open connection (local address, remote address and both ports) are dropped and counted. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_UTCP_MAX_CONN = 16,
    RS_UTCP_SND_CAP = 256 * 1024,
    RS_UTCP_RCV_CAP = 256 * 1024,
    RS_UTCP_RCV_WS = 3,          /* our window scale: RCV_CAP >> 3 fits 16 bits */
    RS_UTCP_OOO_MAX = 32,        /* out-of-order intervals kept */
    RS_UTCP_MIN_MTU = 576,
    RS_UTCP_MAX_MTU = 1500,
};

typedef enum {
    RS_UTCP_ST_FREE = 0,
    RS_UTCP_ST_SYN_SENT,
    RS_UTCP_ST_ESTABLISHED,
    RS_UTCP_ST_FIN_WAIT_1,
    RS_UTCP_ST_FIN_WAIT_2,
    RS_UTCP_ST_CLOSING,
    RS_UTCP_ST_TIME_WAIT,
    RS_UTCP_ST_CLOSE_WAIT,
    RS_UTCP_ST_LAST_ACK,
    RS_UTCP_ST_CLOSED,
} rs_utcp_state_t;

typedef enum {
    RS_UTCP_ERR_NONE = 0,
    RS_UTCP_ERR_REFUSED,         /* RST answered our SYN */
    RS_UTCP_ERR_RESET,           /* RST on an open connection */
    RS_UTCP_ERR_TIMEOUT,         /* retransmissions exhausted */
    RS_UTCP_ERR_ABORTED,         /* we aborted it */
} rs_utcp_err_t;

typedef enum { RS_UTCP_CONNECTING, RS_UTCP_OPEN, RS_UTCP_CLOSED } rs_utcp_phase_t;

typedef struct {
    rs_utcp_phase_t phase;
    rs_utcp_err_t err;
    bool eof;                    /* the peer closed and every byte was read */
    size_t readable, writable;
} rs_utcp_status_t;

typedef struct {
    uint64_t in_packets, out_packets;
    uint64_t drop_ip, drop_fragment, drop_not_tcp, drop_checksum, drop_not_ours, drop_tcp_header;
    uint64_t drop_out_of_window, retransmits, timeouts, fast_retransmits;
} rs_utcp_stats_t;

/* Internals are visible only so the caller can allocate the struct. */
typedef struct {
    uint8_t st, err;
    bool released, peer_fin, fin_queued, rst_pending, ack_now, rexmit_one, syn_due, persist_fire;
    bool in_recovery, rtt_active, fin_ooo, sack_ok;
    bool rtt_seen;               /* a sample was taken: srtt 0 is a real sub-millisecond RTT */
    uint8_t snd_ws, rcv_ws, dupacks, retries, ack_segs, ooo_n;
    uint16_t lport, rport, mss;
    uint32_t rip;
    uint32_t iss, snd_una, snd_nxt, snd_max, snd_wnd, snd_wl1, snd_wl2, snd_base;
    uint32_t irs, rcv_nxt, rcv_adv, rcv_fin_seq;
    uint32_t cwnd, ssthresh, recover;
    uint32_t srtt, rttvar, rto, rtt_seq;
    uint64_t rtt_t0, syn_t0, rto_at, persist_at, delack_at, linger_at;
    uint32_t ooo_s[RS_UTCP_OOO_MAX], ooo_e[RS_UTCP_OOO_MAX];
    uint32_t ooo_recent;         /* start of the latest out-of-order segment: the first SACK block */
    uint32_t snd_head, snd_len, rcv_head, rcv_len;
    uint8_t snd_buf[RS_UTCP_SND_CAP];
    uint8_t rcv_buf[RS_UTCP_RCV_CAP];
} rs_utcp_conn_t;

typedef struct {
    uint32_t local_ip;           /* host order */
    uint16_t mtu, mss;
    uint16_t ip_id;
    uint32_t rr;                 /* round-robin start for output */
    uint64_t rng;
    rs_utcp_stats_t stats;
    rs_utcp_conn_t c[RS_UTCP_MAX_CONN];
} rs_utcp_t;

/* local_ip in host order (e.g. 10.0.0.2 = 0x0A000002); mtu clamped to 576..1500;
 * seed should come from a CSPRNG (ports and initial sequence numbers). */
void rs_utcp_init(rs_utcp_t *s, uint32_t local_ip, uint16_t mtu, uint64_t seed);

/* Starts a connection; returns its id (>= 0) or -1 when every slot is busy. */
[[nodiscard]] int rs_utcp_connect(rs_utcp_t *s, uint32_t remote_ip, uint16_t remote_port, uint64_t now);

/* One received IPv4 packet (the whole datagram from the tunnel). */
void rs_utcp_input(rs_utcp_t *s, const uint8_t *pkt, size_t len, uint64_t now);

/* Runs due timers and writes the next packet to send into out (cap >= mtu). Returns its
 * length, 0 when there is nothing to send now. Call until it returns 0. */
[[nodiscard]] size_t rs_utcp_output(rs_utcp_t *s, uint64_t now, uint8_t *out, size_t cap);

/* When rs_utcp_output() should run next: an absolute time, 0 for "now", UINT64_MAX for never. */
[[nodiscard]] uint64_t rs_utcp_next_timer(const rs_utcp_t *s);

/* Buffered write / read; return the byte count taken / given (0 when full / empty). */
[[nodiscard]] size_t rs_utcp_write(rs_utcp_t *s, int id, const void *data, size_t len);
[[nodiscard]] size_t rs_utcp_read(rs_utcp_t *s, int id, void *out, size_t cap, uint64_t now);

[[nodiscard]] rs_utcp_status_t rs_utcp_status(const rs_utcp_t *s, int id);

/* Close: sends FIN after the buffered data and frees the slot by itself when done. With unread
 * data, or before the connection is open, it aborts (RST) instead. The id is invalid after. */
void rs_utcp_close(rs_utcp_t *s, int id, uint64_t now);
/* Abort: RST now; the id is invalid after. */
void rs_utcp_abort(rs_utcp_t *s, int id);

/* Internet checksum (RFC 1071) of data, folded, not inverted; for tests and the IPv4 header. */
[[nodiscard]] uint16_t rs_utcp_csum_fold(uint32_t sum);

#endif /* RUBRASPICE_UTCP_H */
