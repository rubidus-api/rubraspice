/* SPDX-License-Identifier: MIT */
/* rs_wg: a WireGuard initiator for one peer (plan wg-tunnel P1, D11), without I/O.
 *
 * Noise IKpsk2 handshake (initiation, response, cookie reply), transport data with a replay
 * window, and the timers of the WireGuard paper (section 6). Crypto comes from proven: X25519,
 * BLAKE2s, HKDF-BLAKE2s, ChaCha20-Poly1305 and XChaCha20-Poly1305; nothing is implemented here.
 *
 * The caller owns the clock and the socket: rs_wg_send() seals an IPv4 packet (or stages it
 * until a session exists), rs_wg_recv() takes one UDP payload, rs_wg_poll() gives the next
 * datagram the timers want sent (initiation, staged packets, keepalive). All times are
 * monotonic nanoseconds. Not thread-safe: one lock around every call.
 *
 * We never answer an initiation (initiator only, nothing listens) and never log or return a key.
 * rs_wg_wipe() clears every secret. */
#ifndef RS_WG_H
#define RS_WG_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_WG_INIT_LEN = 148,
    RS_WG_RESP_LEN = 92,
    RS_WG_COOKIE_LEN = 64,
    RS_WG_DATA_OVERHEAD = 32,             /* 16-byte header, 16-byte tag */
    RS_WG_MAX_PACKET = 1500,              /* the largest inner IPv4 packet */
    RS_WG_MAX_DATAGRAM = RS_WG_MAX_PACKET + 15 + RS_WG_DATA_OVERHEAD,
    RS_WG_STAGED = 16,                    /* packets kept while a handshake runs */
    RS_WG_WINDOW = 2048,                  /* replay window, in messages */
};

#define RS_WG_SEC ((int64_t)1000000000)
#define RS_WG_REKEY_AFTER_TIME (120 * RS_WG_SEC)
#define RS_WG_REJECT_AFTER_TIME (180 * RS_WG_SEC)
#define RS_WG_REKEY_ATTEMPT_TIME (90 * RS_WG_SEC)
#define RS_WG_REKEY_TIMEOUT (5 * RS_WG_SEC)
#define RS_WG_KEEPALIVE_TIMEOUT (10 * RS_WG_SEC)
#define RS_WG_COOKIE_MAX_AGE (120 * RS_WG_SEC)
#define RS_WG_REKEY_AFTER_MESSAGES ((uint64_t)1 << 60)
#define RS_WG_REJECT_AFTER_MESSAGES (UINT64_MAX - ((uint64_t)1 << 13))

/* Randomness and the wall clock (for the TAI64N timestamp), replaceable in tests. */
typedef struct {
    void *ctx;
    bool (*random)(void *ctx, uint8_t *out, size_t n);
    int64_t (*wall_ns)(void *ctx);        /* nanoseconds since the Unix epoch */
} rs_wg_env_t;

typedef enum {
    RS_WG_DROP_SHORT,                     /* too short or wrong length for its type */
    RS_WG_DROP_TYPE,                      /* unknown type, or an initiation (we never answer) */
    RS_WG_DROP_INDEX,                     /* no handshake or session with that receiver index */
    RS_WG_DROP_MAC1,
    RS_WG_DROP_AUTH,                      /* AEAD tag or key agreement failed */
    RS_WG_DROP_REPLAY,                    /* counter seen before or older than the window */
    RS_WG_DROP_EXPIRED,                   /* session older than REJECT_AFTER_TIME or out of counters */
    RS_WG_DROP_INNER,                     /* decrypted payload is not an IPv4 packet */
    RS_WG_DROP_STAGED,                    /* staged packet pushed out by a newer one */
    RS_WG_DROP__COUNT
} rs_wg_drop_t;

typedef enum {
    RS_WG_RX_DROPPED,                     /* see rs_wg_stats_t.drops */
    RS_WG_RX_DATA,                        /* *ip_len bytes of IPv4 packet in ip_out */
    RS_WG_RX_KEEPALIVE,
    RS_WG_RX_HANDSHAKE,                   /* a new session: staged packets follow from rs_wg_poll */
    RS_WG_RX_COOKIE,                      /* the peer is under load; the next initiation has mac2 */
} rs_wg_rx_t;

typedef struct {
    uint64_t initiations;                 /* sent */
    uint64_t handshakes;                  /* completed */
    uint64_t cookies;
    uint64_t gave_up;                     /* REKEY_ATTEMPT_TIME passed without a response */
    uint64_t keepalives_sent, keepalives_received;
    uint64_t tx_packets, tx_bytes, rx_packets, rx_bytes;   /* inner IPv4 packets */
    uint64_t drops[RS_WG_DROP__COUNT];
    int64_t last_handshake;               /* monotonic ns; 0: none yet */
} rs_wg_stats_t;

typedef struct {
    uint8_t private_key[32];
    uint8_t peer_public_key[32];
    uint8_t preshared_key[32];            /* zeros when the peer has none */
    uint16_t persistent_keepalive;        /* seconds; 0: off */
    uint16_t mtu;                         /* tunnel MTU: padding never goes past it */
} rs_wg_keys_t;

typedef struct {
    bool valid;
    uint32_t local_idx, remote_idx;
    uint8_t send_key[32], recv_key[32];
    uint64_t send_ctr;
    uint64_t recv_top;                    /* one more than the highest counter accepted */
    uint64_t bitmap[RS_WG_WINDOW / 64];
    int64_t born;
    bool rekey_asked;                     /* the receive-side rekey (165 s) asked once */
} rs_wg_keypair_t;

typedef struct {
    /* static configuration */
    uint8_t s_priv[32], s_pub[32], r_pub[32], psk[32];
    uint8_t ss[32];                       /* DH(s_priv, r_pub) */
    uint8_t c0[32], h0[32];               /* chaining key and hash after the responder's static */
    uint8_t mac1_peer[32], mac1_self[32], cookie_key[32];
    int64_t persistent_keepalive;
    size_t mtu;
    rs_wg_env_t env;

    /* handshake in flight */
    bool hs_pending;
    uint32_t hs_idx;
    uint8_t hs_e_priv[32], hs_c[32], hs_h[32], hs_mac1[16];
    int64_t hs_sent;                      /* when the last initiation left */
    int64_t hs_retry_at;                  /* no new initiation before this (REKEY_TIMEOUT + jitter) */
    bool want_handshake;
    int64_t attempt_start;                /* 0: not trying */
    uint8_t last_tai[12];
    uint8_t cookie[16];
    int64_t cookie_at;
    bool has_cookie;

    /* sessions */
    rs_wg_keypair_t cur, prev;
    bool confirm_pending;                 /* send a keepalive to confirm the new session */
    int64_t last_sent;                    /* any transport message */
    int64_t ack_due_since;                /* data received, nothing sent since; 0: none */
    int64_t unanswered_since;             /* data sent, nothing received since; 0: none */
    int64_t last_auth_recv;               /* last authenticated message (any type) */

    /* packets waiting for a session */
    uint16_t staged_len[RS_WG_STAGED];
    uint8_t staged[RS_WG_STAGED][RS_WG_MAX_PACKET];
    size_t staged_head, staged_count;

    rs_wg_stats_t stats;
} rs_wg_t;

/* PROVEN_ERR_INVALID_ARG for a null pointer or env without random/wall_ns, PROVEN_ERR_UNTRUSTED
 * when the peer key is a low-order point. `now` starts the clocks. */
[[nodiscard]] proven_err_t rs_wg_init(rs_wg_t *w, const rs_wg_keys_t *keys, rs_wg_env_t env, int64_t now);

/* The env of the running program: proven_random_bytes and proven_time_now. */
[[nodiscard]] rs_wg_env_t rs_wg_env_system(void);

/* Asks for a handshake now (the first one before any connection). */
void rs_wg_start(rs_wg_t *w, int64_t now);

/* Seals one IPv4 packet (len <= RS_WG_MAX_PACKET) into `out` (cap >= len + 47) and returns its
 * length in *out_len, or stages it (*out_len 0) and asks for a handshake when no session is
 * usable. PROVEN_ERR_OUT_OF_BOUNDS for a packet or buffer of the wrong size. */
[[nodiscard]] proven_err_t rs_wg_send(rs_wg_t *w, int64_t now, const uint8_t *ip, size_t len, uint8_t *out,
                                      size_t cap, size_t *out_len);

/* One datagram from the peer. ip_out needs len - 32 bytes; *ip_len is set for RS_WG_RX_DATA. */
[[nodiscard]] rs_wg_rx_t rs_wg_recv(rs_wg_t *w, int64_t now, const uint8_t *msg, size_t len, uint8_t *ip_out,
                                    size_t cap, size_t *ip_len);

/* The next datagram due (cap >= RS_WG_MAX_DATAGRAM), or 0. Call until 0 after every send,
 * receive, and at least every few tens of milliseconds. */
[[nodiscard]] size_t rs_wg_poll(rs_wg_t *w, int64_t now, uint8_t *out, size_t cap);

/* Whether a session can carry data now. */
[[nodiscard]] bool rs_wg_ready(const rs_wg_t *w, int64_t now);

/* Whether a handshake is being tried (REKEY_ATTEMPT_TIME not yet over). */
[[nodiscard]] bool rs_wg_trying(const rs_wg_t *w);

void rs_wg_wipe(rs_wg_t *w);

#endif /* RS_WG_H */
