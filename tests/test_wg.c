/* SPDX-License-Identifier: MIT */
/* rs_wg: the WireGuard initiator against messages made by independent Python code
 * (tests/wg_ref/gen_kat.py -> test_wg_kat.h), plus timers in simulated time, rejects and a
 * fuzz pass (plan wg-tunnel P1, T026). Every key is a made-up test pattern. */
#include "test_wg.h"

#include "proven_crypto.h"
#include "rs_wg.h"
#include "rs_wg_link.h"
#include "test_wg_kat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_ASSERT(expr)                                                                                   \
    do {                                                                                                 \
        if (!(expr)) {                                                                                   \
            fprintf(stderr, "test_wg: assertion failed at %s:%d: %s\n", __FILE__, __LINE__, #expr);   \
            return 1;                                                                                    \
        }                                                                                                \
    } while (0)

#define S(x) ((int64_t)(x) * RS_WG_SEC)
#define MS(x) ((int64_t)(x) * 1000000)
#define WALL_BACK 1764000000000000000ll                     /* before KAT_WALL2: the clock stepped back */

/* Scripted randomness (ephemeral key, sender index, jitter per initiation) and wall clock. */
typedef struct {
    uint8_t bytes[3 * 38];
    size_t n, at;
    uint8_t filler;
    int64_t walls[3];
    size_t wall_at;
} tenv_t;

static void put_draw(tenv_t *e, const uint8_t eph[32], uint32_t idx) {
    memcpy(e->bytes + e->n, eph, 32);
    for (int i = 0; i < 4; ++i) e->bytes[e->n + 32 + i] = (uint8_t)(idx >> (8 * i));
    e->bytes[e->n + 36] = e->bytes[e->n + 37] = 0;      /* no jitter */
    e->n += 38;
}

static bool t_random(void *ctx, uint8_t *out, size_t n) {
    tenv_t *e = ctx;
    for (size_t i = 0; i < n; ++i) out[i] = e->at < e->n ? e->bytes[e->at++] : (uint8_t)(e->filler += 37u);
    return true;
}

static int64_t t_wall(void *ctx) {
    tenv_t *e = ctx;
    if (e->wall_at < 3) return e->walls[e->wall_at++];
    return KAT_WALL2 + (int64_t)(e->wall_at++) * RS_WG_SEC;
}

static void tenv_init(tenv_t *e) {
    memset(e, 0, sizeof *e);
    put_draw(e, KAT_E_I1, KAT_IDX1);
    put_draw(e, KAT_E_I2, KAT_IDX2);
    put_draw(e, KAT_E_I3, KAT_IDX3);
    e->walls[0] = KAT_WALL1;
    e->walls[1] = KAT_WALL2;
    e->walls[2] = WALL_BACK;
}

static rs_wg_keys_t kat_keys(uint16_t keepalive) {
    rs_wg_keys_t k = { .persistent_keepalive = keepalive, .mtu = 1420 };
    memcpy(k.private_key, KAT_S_I, 32);
    memcpy(k.peer_public_key, KAT_R_PUB, 32);
    memcpy(k.preshared_key, KAT_PSK, 32);
    return k;
}

static uint8_t out[RS_WG_MAX_DATAGRAM];
static uint8_t ip[RS_WG_MAX_DATAGRAM];

static bool eq(const uint8_t *a, size_t n, const uint8_t *b, size_t m) {
    return n == m && memcmp(a, b, n) == 0;
}

static rs_wg_rx_t rx(rs_wg_t *w, int64_t now, const uint8_t *m, size_t n, size_t *len) {
    static uint8_t copy[RS_WG_MAX_DATAGRAM];
    memcpy(copy, m, n);
    return rs_wg_recv(w, now, copy, n, ip, sizeof ip, len);
}

/* Up to the first session, comparing every message with the Python ones. Leaves now at 6.6 s. */
static int establish(rs_wg_t *w, tenv_t *e, uint16_t keepalive) {
    tenv_init(e);
    rs_wg_keys_t k = kat_keys(keepalive);
    W_ASSERT(rs_wg_init(w, &k, (rs_wg_env_t){ .ctx = e, .random = t_random, .wall_ns = t_wall }, S(1)) == PROVEN_OK);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&k, .size = sizeof k });
    W_ASSERT(rs_wg_poll(w, S(1), out, sizeof out) == 0);   /* nothing asked yet */
    rs_wg_start(w, S(1));
    W_ASSERT(rs_wg_trying(w) && !rs_wg_ready(w, S(1)));
    size_t n = rs_wg_poll(w, S(1), out, sizeof out);
    W_ASSERT(eq(out, n, KAT_INIT1, sizeof KAT_INIT1));
    W_ASSERT(rs_wg_poll(w, S(1), out, sizeof out) == 0);
    size_t len;
    W_ASSERT(rx(w, S(1) + MS(20), KAT_COOKIE_REPLY, sizeof KAT_COOKIE_REPLY, &len) == RS_WG_RX_COOKIE);
    W_ASSERT(rs_wg_poll(w, S(5), out, sizeof out) == 0);   /* REKEY_TIMEOUT not over */
    n = rs_wg_poll(w, MS(6500), out, sizeof out);
    W_ASSERT(eq(out, n, KAT_INIT2, sizeof KAT_INIT2));      /* new ephemeral, mac2 from the cookie */
    /* a response for the first initiation's index is not taken (that handshake is gone) */
    uint8_t stale[RS_WG_RESP_LEN];
    memcpy(stale, KAT_RESP, sizeof stale);
    stale[8] ^= 0x44;
    W_ASSERT(rx(w, MS(6550), stale, sizeof stale, &len) == RS_WG_RX_DROPPED && w->stats.drops[RS_WG_DROP_INDEX] == 1);
    W_ASSERT(rx(w, MS(6600), KAT_RESP, sizeof KAT_RESP, &len) == RS_WG_RX_HANDSHAKE);
    W_ASSERT(rs_wg_ready(w, MS(6600)) && !rs_wg_trying(w) && w->stats.handshakes == 1);
    n = rs_wg_poll(w, MS(6600), out, sizeof out);
    W_ASSERT(eq(out, n, KAT_KEEPALIVE, sizeof KAT_KEEPALIVE));   /* the initiator confirms first */
    W_ASSERT(rs_wg_poll(w, MS(6600), out, sizeof out) == 0);
    return 0;
}

static int test_kat_session(void) {
    static rs_wg_t w;
    tenv_t e;
    if (establish(&w, &e, 0)) return 1;
    int64_t t = MS(6600);
    size_t n = 0, len = 0;
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK);
    W_ASSERT(eq(out, n, KAT_DATA_OUT, sizeof KAT_DATA_OUT));
    /* an outgoing full-MTU packet is not padded past the MTU either */
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_FULL, sizeof KAT_PKT_FULL, out, sizeof out, &n) == PROVEN_OK &&
             n == sizeof KAT_PKT_FULL + RS_WG_DATA_OVERHEAD);
    W_ASSERT(rx(&w, t, KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DATA);
    W_ASSERT(eq(ip, len, KAT_PKT_IN, sizeof KAT_PKT_IN));     /* padding cut by the IPv4 length */
    W_ASSERT(rx(&w, t, KAT_DATA_FULL, sizeof KAT_DATA_FULL, &len) == RS_WG_RX_DATA);
    W_ASSERT(eq(ip, len, KAT_PKT_FULL, sizeof KAT_PKT_FULL));
    W_ASSERT(rx(&w, t, KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DROPPED &&
             w.stats.drops[RS_WG_DROP_REPLAY] == 1);

    /* passive keepalive: data came in, nothing to send for KEEPALIVE_TIMEOUT */
    W_ASSERT(rs_wg_poll(&w, S(16), out, sizeof out) == 0);
    n = rs_wg_poll(&w, MS(16600), out, sizeof out);
    W_ASSERT(n == 32 && out[0] == 4 && out[8] == 3);        /* counter 3: keepalive, 2 data before */
    W_ASSERT(rs_wg_poll(&w, S(30), out, sizeof out) == 0);

    /* REKEY_AFTER_TIME: sending asks for a new handshake, the old session still carries data */
    t = MS(6600) + S(120);
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK && n > 0);
    n = rs_wg_poll(&w, t, out, sizeof out);
    W_ASSERT(eq(out, n, KAT_INIT3, sizeof KAT_INIT3));      /* clock went back: timestamp last + 1 */
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK && n > 0);
    t += MS(100);
    W_ASSERT(rx(&w, t, KAT_RESP2, sizeof KAT_RESP2, &len) == RS_WG_RX_HANDSHAKE && w.stats.handshakes == 2);
    n = rs_wg_poll(&w, t, out, sizeof out);
    W_ASSERT(eq(out, n, KAT_KEEPALIVE2, sizeof KAT_KEEPALIVE2));
    /* a late packet of the previous session is still taken; the new one too */
    W_ASSERT(rx(&w, t, KAT_DATA_OLD, sizeof KAT_DATA_OLD, &len) == RS_WG_RX_DATA && eq(ip, len, KAT_PKT_IN, sizeof KAT_PKT_IN));
    W_ASSERT(rx(&w, t, KAT_DATA_NEW, sizeof KAT_DATA_NEW, &len) == RS_WG_RX_DATA && eq(ip, len, KAT_PKT_IN, sizeof KAT_PKT_IN));
    /* the previous session ends REJECT_AFTER_TIME after it began */
    W_ASSERT(rx(&w, MS(6600) + S(180), KAT_DATA_OLD2, sizeof KAT_DATA_OLD2, &len) == RS_WG_RX_DROPPED &&
             w.stats.drops[RS_WG_DROP_EXPIRED] == 1);
    rs_wg_wipe(&w);
    return 0;
}

static int test_replay_window(void) {
    static rs_wg_t w;
    tenv_t e;
    if (establish(&w, &e, 0)) return 1;
    int64_t t = MS(6600) + S(120);
    size_t n, len;
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK);
    W_ASSERT(rs_wg_poll(&w, t, out, sizeof out) == RS_WG_INIT_LEN);
    W_ASSERT(rx(&w, t, KAT_RESP2, sizeof KAT_RESP2, &len) == RS_WG_RX_HANDSHAKE);
    for (size_t i = 0; i < sizeof KAT_WIN_OK; ++i) {
        rs_wg_rx_t r = rx(&w, t, KAT_WIN_MSG[i], sizeof KAT_WIN_MSG[i], &len);
        if ((r == RS_WG_RX_DATA) != KAT_WIN_OK[i]) {
            fprintf(stderr, "test_wg: replay window case %zu\n", i);
            return 1;
        }
    }
    rs_wg_wipe(&w);
    return 0;
}

/* A response with a valid mac1 but a wrong key confirmation, and other forgeries. */
static int test_rejects(void) {
    static rs_wg_t w;
    tenv_t e;
    tenv_init(&e);
    rs_wg_keys_t k = kat_keys(0);
    W_ASSERT(rs_wg_init(&w, &k, (rs_wg_env_t){ .ctx = &e, .random = t_random, .wall_ns = t_wall }, S(1)) == PROVEN_OK);
    rs_wg_start(&w, S(1));
    W_ASSERT(rs_wg_poll(&w, S(1), out, sizeof out) == RS_WG_INIT_LEN);
    W_ASSERT(rx(&w, S(1), KAT_COOKIE_REPLY, sizeof KAT_COOKIE_REPLY, &(size_t){ 0 }) == RS_WG_RX_COOKIE);
    W_ASSERT(rs_wg_poll(&w, MS(6500), out, sizeof out) == RS_WG_INIT_LEN);
    size_t len;
    uint8_t m[RS_WG_RESP_LEN];

    uint8_t pub[32], mac1_key[32];
    proven_x25519_public(pub, KAT_S_I);
    proven_blake2s_t st;
    W_ASSERT(proven_blake2s_init(&st, 32, (proven_mem_view_t){ 0 }) == PROVEN_OK);
    proven_blake2s_update(&st, (proven_mem_view_t){ .ptr = (const proven_byte_t *)"mac1----", .size = 8 });
    proven_blake2s_update(&st, (proven_mem_view_t){ .ptr = pub, .size = 32 });
    proven_blake2s_final(&st, mac1_key);
    static const int flip_at[] = { 13, 30, 45, 59 };       /* e_r and the empty AEAD, mac1 made valid */
    for (size_t f = 0; f < 4; ++f) {
        memcpy(m, KAT_RESP, sizeof m);
        m[flip_at[f]] ^= 1;
        W_ASSERT(proven_blake2s((proven_mem_view_t){ .ptr = mac1_key, .size = 32 }, (proven_mem_view_t){ .ptr = m, .size = 60 },
                                (proven_mem_mut_t){ .ptr = m + 60, .size = 16 }) == PROVEN_OK);
        W_ASSERT(rx(&w, MS(6550), m, sizeof m, &len) == RS_WG_RX_DROPPED);
    }
    W_ASSERT(w.stats.drops[RS_WG_DROP_AUTH] == 4 && !rs_wg_ready(&w, MS(6550)));
    memcpy(m, KAT_RESP, sizeof m);
    m[70] ^= 1;                                             /* mac1 itself */
    W_ASSERT(rx(&w, MS(6550), m, sizeof m, &len) == RS_WG_RX_DROPPED && w.stats.drops[RS_WG_DROP_MAC1] == 1);
    W_ASSERT(rx(&w, MS(6550), KAT_RESP, sizeof KAT_RESP - 1, &len) == RS_WG_RX_DROPPED);
    W_ASSERT(rx(&w, MS(6550), KAT_INIT1, sizeof KAT_INIT1, &len) == RS_WG_RX_DROPPED &&
             w.stats.drops[RS_WG_DROP_TYPE] == 1);          /* we never answer an initiation */
    W_ASSERT(rx(&w, MS(6550), KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DROPPED &&
             w.stats.drops[RS_WG_DROP_INDEX] == 1);         /* data before any session */
    uint8_t ck[RS_WG_COOKIE_LEN];
    memcpy(ck, KAT_COOKIE_REPLY, sizeof ck);
    ck[4] ^= 0x22;                                          /* the cookie was for init1's index */
    W_ASSERT(rx(&w, MS(6550), ck, sizeof ck, &len) == RS_WG_RX_DROPPED);
    /* the forgeries did not disturb the real handshake */
    W_ASSERT(rx(&w, MS(6600), KAT_RESP, sizeof KAT_RESP, &len) == RS_WG_RX_HANDSHAKE);
    W_ASSERT(rx(&w, MS(6600), KAT_RESP, sizeof KAT_RESP, &len) == RS_WG_RX_DROPPED);   /* only once */
    W_ASSERT(rx(&w, MS(6600), KAT_INIT1, sizeof KAT_INIT1, &len) == RS_WG_RX_DROPPED && !rs_wg_trying(&w));
    uint8_t d[sizeof KAT_DATA_IN];
    memcpy(d, KAT_DATA_IN, sizeof d);
    d[sizeof d - 1] ^= 0x80;                                /* tag */
    W_ASSERT(rx(&w, MS(6600), d, sizeof d, &len) == RS_WG_RX_DROPPED);
    memcpy(d, KAT_DATA_IN, sizeof d);
    d[9] ^= 1;                                              /* counter: changes the nonce */
    W_ASSERT(rx(&w, MS(6600), d, sizeof d, &len) == RS_WG_RX_DROPPED);
    W_ASSERT(rx(&w, MS(6600), KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DATA);   /* still fine */
    W_ASSERT(w.stats.drops[RS_WG_DROP_AUTH] == 6);

    /* a low-order peer key is refused at init */
    rs_wg_keys_t bad = kat_keys(0);
    memset(bad.peer_public_key, 0, 32);
    static rs_wg_t w2;
    W_ASSERT(rs_wg_init(&w2, &bad, rs_wg_env_system(), 0) == PROVEN_ERR_UNTRUSTED);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&k, .size = sizeof k });
    rs_wg_wipe(&w);
    return 0;
}

/* Timers without a peer: staging, retries with fresh initiations, giving up, the 15 s rule,
 * persistent keepalive, expiry. */
static int test_timers(void) {
    static rs_wg_t w;
    tenv_t e;
    size_t n, len;

    /* staged until the session exists, sent in order after the confirming data */
    if (establish(&w, &e, 25)) return 1;
    int64_t t = MS(6600);
    W_ASSERT(rs_wg_poll(&w, t + S(24), out, sizeof out) == 0);
    n = rs_wg_poll(&w, t + S(25), out, sizeof out);
    W_ASSERT(n == 32 && out[8] == 1);                       /* persistent keepalive, counter 1 */
    W_ASSERT(rs_wg_poll(&w, t + S(26), out, sizeof out) == 0);

    /* data sent, nothing back for KEEPALIVE + REKEY_TIMEOUT: a new handshake */
    t += S(30);
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK && n > 0);
    W_ASSERT(rs_wg_poll(&w, t + S(14), out, sizeof out) == 0);
    W_ASSERT(rs_wg_poll(&w, t + S(15), out, sizeof out) == RS_WG_INIT_LEN && w.stats.initiations == 3);
    /* no answer: a fresh initiation every REKEY_TIMEOUT (+ jitter), give up after 90 s */
    uint32_t idx_prev = w.hs_idx;
    W_ASSERT(rs_wg_poll(&w, t + S(19), out, sizeof out) == 0);
    W_ASSERT(rs_wg_poll(&w, t + S(21), out, sizeof out) == RS_WG_INIT_LEN && w.hs_idx != idx_prev);
    int64_t start = t + S(15);
    for (int64_t s = t + S(22); s < start + S(90); s += MS(500)) (void)rs_wg_poll(&w, s, out, sizeof out);
    uint64_t tries = w.stats.initiations;
    W_ASSERT(tries >= 17 && tries <= 21);                   /* about 90 / (5 + jitter) */
    (void)rs_wg_poll(&w, start + S(90), out, sizeof out);
    W_ASSERT(w.stats.gave_up == 1 && !rs_wg_trying(&w));
    W_ASSERT(rs_wg_poll(&w, start + S(91), out, sizeof out) == 0);

    /* the old session is unusable after REJECT_AFTER_TIME: data is staged and a handshake asked */
    t = MS(6600) + S(180);
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK && n == 0);
    W_ASSERT(w.staged_count == 1 && rs_wg_trying(&w) && !rs_wg_ready(&w, t));
    for (int i = 0; i < RS_WG_STAGED + 3; ++i)
        W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, sizeof out, &n) == PROVEN_OK && n == 0);
    W_ASSERT(w.staged_count == RS_WG_STAGED && w.stats.drops[RS_WG_DROP_STAGED] == 4);
    W_ASSERT(rs_wg_poll(&w, t, out, sizeof out) == RS_WG_INIT_LEN);
    for (int64_t s = t; s <= t + S(91); s += S(1)) (void)rs_wg_poll(&w, s, out, sizeof out);
    W_ASSERT(w.stats.gave_up == 2 && w.staged_count == 0 && w.stats.drops[RS_WG_DROP_STAGED] == 4 + RS_WG_STAGED);
    /* after 3 x REJECT_AFTER_TIME every key is gone */
    (void)rs_wg_poll(&w, MS(6600) + S(540), out, sizeof out);
    W_ASSERT(!w.cur.valid && !w.prev.valid);
    W_ASSERT(rx(&w, MS(6600) + S(540), KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DROPPED);
    /* the peer's initiation is never answered, but it starts our own handshake when we have no
     * session (long idle); not while a fresh session exists */
    W_ASSERT(!rs_wg_trying(&w));
    W_ASSERT(rx(&w, MS(6600) + S(541), KAT_INIT1, sizeof KAT_INIT1, &len) == RS_WG_RX_DROPPED && rs_wg_trying(&w));
    W_ASSERT(rs_wg_poll(&w, MS(6600) + S(541), out, sizeof out) == RS_WG_INIT_LEN);

    /* bad arguments */
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, 0, out, sizeof out, &n) == PROVEN_ERR_OUT_OF_BOUNDS);
    W_ASSERT(rs_wg_send(&w, t, KAT_PKT_OUT, sizeof KAT_PKT_OUT, out, 40, &n) == PROVEN_ERR_OUT_OF_BOUNDS);
    W_ASSERT(rs_wg_poll(&w, t, out, 100) == 0);
    rs_wg_wipe(&w);
    for (size_t i = 0; i < sizeof w; ++i) W_ASSERT(((uint8_t *)&w)[i] == 0);
    return 0;
}

/* Random and mutated datagrams in an established session: never accepted, never a crash. */
static int test_fuzz(void) {
    static rs_wg_t w;
    tenv_t e;
    if (establish(&w, &e, 0)) return 1;
    size_t len;
    /* the genuine ones first: a mutation that undoes itself is then a replay */
    W_ASSERT(rx(&w, MS(6600), KAT_DATA_IN, sizeof KAT_DATA_IN, &len) == RS_WG_RX_DATA);
    W_ASSERT(rx(&w, MS(6600), KAT_DATA_FULL, sizeof KAT_DATA_FULL, &len) == RS_WG_RX_DATA);
    uint32_t seed = 12345u;
    uint8_t m[1600];
    const uint8_t *src[] = { KAT_RESP, KAT_COOKIE_REPLY, KAT_DATA_IN, KAT_DATA_FULL };
    const size_t src_len[] = { sizeof KAT_RESP, sizeof KAT_COOKIE_REPLY, sizeof KAT_DATA_IN, sizeof KAT_DATA_FULL };
    for (int it = 0; it < 20000; ++it) {
        seed = seed * 1103515245u + 12345u;
        size_t which = (seed >> 16) % 5u, n;
        if (which == 4) {
            n = (seed >> 8) % sizeof m;
            for (size_t i = 0; i < n; ++i) m[i] = (uint8_t)((seed = seed * 1103515245u + 12345u) >> 16);
            if (n >= 4 && (seed & 1u)) { m[0] = (uint8_t)(1 + (seed >> 3) % 4); m[1] = m[2] = m[3] = 0; }
        } else {
            n = src_len[which];
            memcpy(m, src[which], n);
            size_t flips = 1 + (seed >> 20) % 3u;
            for (size_t f = 0; f < flips; ++f) {
                seed = seed * 1103515245u + 12345u;
                m[(seed >> 8) % n] ^= (uint8_t)(1u << ((seed >> 4) & 7u));
            }
            if ((seed >> 28) == 0) n = (seed >> 10) % (n + 1);
        }
        rs_wg_rx_t r = rs_wg_recv(&w, MS(7000), m, n, ip, sizeof ip, &len);
        W_ASSERT(r == RS_WG_RX_DROPPED);
    }
    W_ASSERT(w.stats.handshakes == 1 && w.stats.rx_packets == 2);
    rs_wg_wipe(&w);
    return 0;
}

/* rs_wg_link over loopback UDP: the handshake (bytes as in the vectors), a response from another
 * address ignored, and decrypted packets taken only from inside AllowedIPs. */
typedef struct { rs_wg_link_t *l; proven_err_t err; } hs_job_t;
static void hs_thread(void *ctx) {
    hs_job_t *j = ctx;
    j->err = rs_wg_link_handshake(j->l, proven_net_deadline_in(5000), nullptr, nullptr);
}

static int test_link_filters(void) {
    proven_net_udp_t peer = { 0 }, other = { 0 };
    proven_net_addr_t peer_at, other_at, link_at;
    W_ASSERT(proven_net_udp_open(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &peer, &peer_at) == PROVEN_OK);
    W_ASSERT(proven_net_udp_open(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &other, &other_at) == PROVEN_OK);
    static rs_wg_conf_t c;
    memset(&c, 0, sizeof c);
    memcpy(c.private_key, KAT_S_I, 32);
    memcpy(c.peer_public_key, KAT_R_PUB, 32);
    memcpy(c.preshared_key, KAT_PSK, 32);
    c.has_preshared_key = true;
    c.address = (rs_wg_cidr_t){ .ip = 0x0A090002u, .prefix = 24 };
    c.mtu = 1420;
    c.allowed[0] = (rs_wg_cidr_t){ .ip = 0x0A090000u, .prefix = 24 };
    c.allowed_count = 1;
    c.persistent_keepalive = 0;
    tenv_t e;
    tenv_init(&e);
    rs_wg_link_t *l = nullptr;
    rs_wg_link_options_t o = { .conf = &c, .endpoint = peer_at,
                               .env = { .ctx = &e, .random = t_random, .wall_ns = t_wall } };
    W_ASSERT(rs_wg_link_open(proven_heap_allocator(), &o, &l) == PROVEN_OK);
    rs_wg_conf_wipe(&c);
    hs_job_t j = { .l = l, .err = PROVEN_ERR_TIMEOUT };
    proven_thread_t th = { 0 };
    W_ASSERT(proven_thread_create(&th, nullptr, hs_thread, &j) == PROVEN_OK);
    uint8_t b[2048];
    proven_result_size_t r = proven_net_udp_recv_from(&peer, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }, &link_at,
                                                      proven_net_deadline_in(3000));
    W_ASSERT(proven_is_ok(r.err) && eq(b, r.value, KAT_INIT1, sizeof KAT_INIT1));
    /* the right response from the wrong address: not taken */
    W_ASSERT(proven_net_udp_send_to(&other, link_at, (proven_mem_view_t){ .ptr = KAT_RESP_I1, .size = sizeof KAT_RESP_I1 },
                                    proven_net_deadline_in(1000)) == PROVEN_OK);
    proven_time_sleep(150);
    rs_wg_link_stats_t st;
    rs_wg_link_stats(l, &st);
    W_ASSERT(st.foreign == 1 && st.wg.handshakes == 0 && !st.ready);
    W_ASSERT(proven_net_udp_send_to(&peer, link_at, (proven_mem_view_t){ .ptr = KAT_RESP_I1, .size = sizeof KAT_RESP_I1 },
                                    proven_net_deadline_in(1000)) == PROVEN_OK);
    (void)proven_thread_join(&th);
    W_ASSERT(j.err == PROVEN_OK);
    r = proven_net_udp_recv_from(&peer, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }, nullptr, proven_net_deadline_in(3000));
    W_ASSERT(proven_is_ok(r.err) && r.value == 32 && b[0] == 4);    /* the confirming keepalive */
    /* outside AllowedIPs first, then inside: only the second comes out of the link */
    W_ASSERT(proven_net_udp_send_to(&peer, link_at, (proven_mem_view_t){ .ptr = KAT_DATA_OUTSIDE, .size = sizeof KAT_DATA_OUTSIDE },
                                    proven_net_deadline_in(1000)) == PROVEN_OK);
    W_ASSERT(proven_net_udp_send_to(&peer, link_at, (proven_mem_view_t){ .ptr = KAT_DATA_ALLOWED, .size = sizeof KAT_DATA_ALLOWED },
                                    proven_net_deadline_in(1000)) == PROVEN_OK);
    rs_tunnel_link_t tl = rs_wg_link_as_tunnel(l);
    r = tl.recv_fn(tl.ctx, b, sizeof b, proven_net_deadline_in(3000));
    W_ASSERT(proven_is_ok(r.err) && eq(b, r.value, KAT_PKT_ALLOWED, sizeof KAT_PKT_ALLOWED));
    rs_wg_link_stats(l, &st);
    W_ASSERT(st.not_allowed == 1 && st.foreign == 1 && st.wg.handshakes == 1 && st.ready && st.wg.rx_packets == 2);
    W_ASSERT(st.wg.keepalives_sent == 1);
    W_ASSERT(st.keepalive_s == RS_WG_LINK_DEFAULT_KEEPALIVE);       /* no PersistentKeepalive: the floor (D13) */
    rs_wg_link_close(l);
    /* a value in the .conf wins over the floor */
    memcpy(c.private_key, KAT_S_I, 32);
    memcpy(c.peer_public_key, KAT_R_PUB, 32);
    c.address = (rs_wg_cidr_t){ .ip = 0x0A090002u, .prefix = 24 };
    c.mtu = 1420;
    c.allowed[0] = (rs_wg_cidr_t){ .ip = 0x0A090000u, .prefix = 24 };
    c.allowed_count = 1;
    c.persistent_keepalive = 7;
    tenv_init(&e);
    W_ASSERT(rs_wg_link_open(proven_heap_allocator(), &o, &l) == PROVEN_OK);
    rs_wg_conf_wipe(&c);
    rs_wg_link_stats(l, &st);
    W_ASSERT(st.keepalive_s == 7 && !st.ready);
    rs_wg_link_close(l);
    (void)proven_net_udp_close(&peer);
    (void)proven_net_udp_close(&other);
    return 0;
}

int test_wg_run_all(void) {
    if (test_kat_session()) return 1;
    if (test_replay_window()) return 1;
    if (test_rejects()) return 1;
    if (test_timers()) return 1;
    if (test_fuzz()) return 1;
    if (test_link_filters()) return 1;
    printf("rubraspice test_wg: handshake, cookie/mac2, data and rekey against Python vectors, replay window, rejects, timers, fuzz, link filters over UDP passed\n");
    return 0;
}
