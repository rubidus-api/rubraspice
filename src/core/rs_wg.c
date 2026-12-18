/* SPDX-License-Identifier: MIT */
/* rs_wg: WireGuard initiator without I/O (plan wg-tunnel P1). Written from the WireGuard paper
 * (sections 5 and 6) and wireguard.com/protocol. See rs_wg.h. */
#include "rs_wg.h"

#include "proven_crypto.h"

#include <string.h>

static const uint8_t CONSTRUCTION[] = "Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s";
static const uint8_t IDENTIFIER[] = "WireGuard v1 zx2c4 Jason@zx2c4.com";
static const uint8_t LABEL_MAC1[] = "mac1----";
static const uint8_t LABEL_COOKIE[] = "cookie--";

enum { TYPE_INIT = 1, TYPE_RESP = 2, TYPE_COOKIE = 3, TYPE_DATA = 4 };

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t get64(const uint8_t *p) {
    return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}

static proven_mem_view_t mv(const void *p, size_t n) {
    return (proven_mem_view_t){ .ptr = (const proven_byte_t *)p, .size = n };
}
static void wipe(void *p, size_t n) {
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n });
}

/* HASH(a || b) */
static void hash2(uint8_t out[32], const void *a, size_t alen, const void *b, size_t blen) {
    proven_blake2s_t st;
    (void)proven_blake2s_init(&st, 32, mv(nullptr, 0));
    proven_blake2s_update(&st, mv(a, alen));
    proven_blake2s_update(&st, mv(b, blen));
    proven_blake2s_final(&st, out);
}

/* MAC(key, data): keyed BLAKE2s with 16 bytes out (key: 32 bytes for mac1, the 16-byte cookie for mac2) */
static void mac16(uint8_t out[16], const uint8_t *key, size_t klen, const uint8_t *data, size_t len) {
    (void)proven_blake2s(mv(key, klen), mv(data, len), (proven_mem_mut_t){ .ptr = out, .size = 16 });
}

/* KDFn(ck, x) is HKDF-BLAKE2s with ck as the salt and an empty info: n*32 bytes into out. */
static void kdf(uint8_t *out, size_t n, const uint8_t ck[32], const uint8_t *x, size_t xlen) {
    (void)proven_hkdf(PROVEN_HMAC_BLAKE2S, mv(ck, 32), mv(x, xlen), mv(nullptr, 0),
                      (proven_mem_mut_t){ .ptr = out, .size = n * 32 });
}

static void nonce_of(uint8_t nonce[12], uint64_t ctr) {
    memset(nonce, 0, 4);
    put64(nonce + 4, ctr);
}

/* out = ciphertext || tag (len + 16 bytes); out may be plain */
static void aead_seal(const uint8_t key[32], uint64_t ctr, const uint8_t *plain, size_t len, const uint8_t *aad,
                      size_t alen, uint8_t *out) {
    uint8_t nonce[12];
    nonce_of(nonce, ctr);
    proven_chacha20_poly1305_seal(key, nonce, mv(aad, alen), mv(plain, len), out, out + len);
}

/* in = ciphertext || tag (len + 16 bytes) */
static bool aead_open(const uint8_t key[32], uint64_t ctr, const uint8_t *in, size_t len, const uint8_t *aad,
                      size_t alen, uint8_t *out) {
    uint8_t nonce[12];
    nonce_of(nonce, ctr);
    return proven_is_ok(proven_chacha20_poly1305_open(key, nonce, mv(aad, alen), mv(in, len), in + len, out));
}

static bool sys_random(void *ctx, uint8_t *out, size_t n) {
    (void)ctx;
    return proven_random_bytes(out, n);
}
static int64_t sys_wall(void *ctx) {
    (void)ctx;
    return (int64_t)proven_time_now();
}

rs_wg_env_t rs_wg_env_system(void) {
    return (rs_wg_env_t){ .ctx = nullptr, .random = sys_random, .wall_ns = sys_wall };
}

proven_err_t rs_wg_init(rs_wg_t *w, const rs_wg_keys_t *keys, rs_wg_env_t env, int64_t now) {
    if (!w || !keys || !env.random || !env.wall_ns) return PROVEN_ERR_INVALID_ARG;
    memset(w, 0, sizeof *w);
    memcpy(w->s_priv, keys->private_key, 32);
    memcpy(w->r_pub, keys->peer_public_key, 32);
    memcpy(w->psk, keys->preshared_key, 32);
    proven_x25519_public(w->s_pub, w->s_priv);
    if (!proven_is_ok(proven_x25519(w->ss, w->s_priv, w->r_pub))) {
        rs_wg_wipe(w);
        return PROVEN_ERR_UNTRUSTED;
    }
    hash2(w->c0, CONSTRUCTION, sizeof CONSTRUCTION - 1, nullptr, 0);
    hash2(w->h0, w->c0, 32, IDENTIFIER, sizeof IDENTIFIER - 1);
    hash2(w->h0, w->h0, 32, w->r_pub, 32);
    hash2(w->mac1_peer, LABEL_MAC1, sizeof LABEL_MAC1 - 1, w->r_pub, 32);
    hash2(w->mac1_self, LABEL_MAC1, sizeof LABEL_MAC1 - 1, w->s_pub, 32);
    hash2(w->cookie_key, LABEL_COOKIE, sizeof LABEL_COOKIE - 1, w->r_pub, 32);
    w->persistent_keepalive = (int64_t)keys->persistent_keepalive * RS_WG_SEC;
    w->mtu = keys->mtu ? keys->mtu : RS_WG_MAX_PACKET;
    w->env = env;
    w->last_sent = now;
    return PROVEN_OK;
}

static void wipe_keypair(rs_wg_keypair_t *k) {
    wipe(k, sizeof *k);
}

static void wipe_handshake(rs_wg_t *w) {
    wipe(w->hs_e_priv, sizeof w->hs_e_priv);
    wipe(w->hs_c, sizeof w->hs_c);
    wipe(w->hs_h, sizeof w->hs_h);
    w->hs_pending = false;
}

void rs_wg_wipe(rs_wg_t *w) {
    if (w) wipe(w, sizeof *w);
}

void rs_wg_start(rs_wg_t *w, int64_t now) {
    (void)now;
    w->want_handshake = true;
}

static bool usable(const rs_wg_keypair_t *k, int64_t now) {
    return k->valid && now - k->born < RS_WG_REJECT_AFTER_TIME && k->send_ctr < RS_WG_REJECT_AFTER_MESSAGES;
}

bool rs_wg_ready(const rs_wg_t *w, int64_t now) {
    return usable(&w->cur, now);
}

bool rs_wg_trying(const rs_wg_t *w) {
    return w->want_handshake || w->hs_pending;
}

/* TAI64N of the wall clock, strictly greater than the last one sent (the responder rejects
 * an initiation whose timestamp is not newer: a clock step back must not lock us out). */
static void timestamp(rs_wg_t *w, uint8_t out[12]) {
    int64_t ns = w->env.wall_ns(w->env.ctx);
    if (ns < 0) ns = 0;
    uint64_t sec = 0x400000000000000Aull + (uint64_t)(ns / RS_WG_SEC);
    uint32_t nsec = (uint32_t)(ns % RS_WG_SEC);
    for (int i = 0; i < 8; ++i) out[i] = (uint8_t)(sec >> (56 - 8 * i));
    for (int i = 0; i < 4; ++i) out[8 + i] = (uint8_t)(nsec >> (24 - 8 * i));
    if (memcmp(out, w->last_tai, 12) <= 0) {
        memcpy(out, w->last_tai, 12);
        for (int i = 11; i >= 0; --i)
            if (++out[i] != 0) break;
    }
    memcpy(w->last_tai, out, 12);
}

/* Handshake initiation (type 1, 148 bytes). 0 when randomness or the key agreement failed. */
static size_t build_initiation(rs_wg_t *w, int64_t now, uint8_t *msg) {
    uint8_t e_priv[32], e_pub[32], c[32], h[32], ck[64], dh[32], tai[12];
    uint8_t idx_b[4], jit[2];
    if (!w->env.random(w->env.ctx, e_priv, 32) || !w->env.random(w->env.ctx, idx_b, 4) ||
        !w->env.random(w->env.ctx, jit, 2)) {
        wipe(e_priv, 32);
        return 0;
    }
    proven_x25519_public(e_pub, e_priv);
    memcpy(c, w->c0, 32);
    memcpy(h, w->h0, 32);
    kdf(c, 1, c, e_pub, 32);
    hash2(h, h, 32, e_pub, 32);
    if (!proven_is_ok(proven_x25519(dh, e_priv, w->r_pub))) {
        wipe(e_priv, 32);
        return 0;
    }
    kdf(ck, 2, c, dh, 32);                                  /* ck = C || k */
    memcpy(c, ck, 32);
    memset(msg, 0, RS_WG_INIT_LEN);
    msg[0] = TYPE_INIT;
    put32(msg + 4, get32(idx_b));
    memcpy(msg + 8, e_pub, 32);
    aead_seal(ck + 32, 0, w->s_pub, 32, h, 32, msg + 40);   /* encrypted static: 48 bytes */
    hash2(h, h, 32, msg + 40, 48);
    kdf(ck, 2, c, w->ss, 32);
    memcpy(c, ck, 32);
    timestamp(w, tai);
    aead_seal(ck + 32, 0, tai, 12, h, 32, msg + 88);        /* encrypted timestamp: 28 bytes */
    hash2(h, h, 32, msg + 88, 28);
    mac16(msg + 116, w->mac1_peer, 32, msg, 116);
    if (w->has_cookie && now - w->cookie_at < RS_WG_COOKIE_MAX_AGE) mac16(msg + 132, w->cookie, 16, msg, 132);

    wipe_handshake(w);
    w->hs_pending = true;
    w->hs_idx = get32(idx_b);
    memcpy(w->hs_e_priv, e_priv, 32);
    memcpy(w->hs_c, c, 32);
    memcpy(w->hs_h, h, 32);
    memcpy(w->hs_mac1, msg + 116, 16);
    w->hs_sent = now;
    w->hs_retry_at = now + RS_WG_REKEY_TIMEOUT + (int64_t)(((unsigned)jit[0] | ((unsigned)jit[1] << 8)) % 334u) * 1000000;
    w->stats.initiations++;
    wipe(e_priv, 32);
    wipe(c, 32);
    wipe(h, 32);
    wipe(ck, 64);
    wipe(dh, 32);
    return RS_WG_INIT_LEN;
}

/* Transport data (type 4) on the current session: an inner packet, or a keepalive (len 0). */
static size_t seal_data(rs_wg_t *w, int64_t now, const uint8_t *plain, size_t len, uint8_t *out) {
    rs_wg_keypair_t *k = &w->cur;
    size_t padded = (len + 15u) & ~(size_t)15u;           /* to 16, but not past the MTU */
    if (padded > w->mtu) padded = len > w->mtu ? len : w->mtu;
    out[0] = TYPE_DATA;
    out[1] = out[2] = out[3] = 0;
    put32(out + 4, k->remote_idx);
    put64(out + 8, k->send_ctr);
    if (len) memmove(out + 16, plain, len);
    memset(out + 16 + len, 0, padded - len);
    aead_seal(k->send_key, k->send_ctr, out + 16, padded, nullptr, 0, out + 16);
    k->send_ctr++;
    w->last_sent = now;
    w->ack_due_since = 0;
    w->confirm_pending = false;
    if (len) {
        w->stats.tx_packets++;
        w->stats.tx_bytes += len;
        if (w->unanswered_since == 0) w->unanswered_since = now;
    } else {
        w->stats.keepalives_sent++;
    }
    if (now - k->born >= RS_WG_REKEY_AFTER_TIME || k->send_ctr >= RS_WG_REKEY_AFTER_MESSAGES) w->want_handshake = true;
    return 16 + padded + 16;
}

proven_err_t rs_wg_send(rs_wg_t *w, int64_t now, const uint8_t *ip, size_t len, uint8_t *out, size_t cap,
                        size_t *out_len) {
    *out_len = 0;
    if (!ip || len == 0 || len > RS_WG_MAX_PACKET || cap < len + 15u + RS_WG_DATA_OVERHEAD)
        return PROVEN_ERR_OUT_OF_BOUNDS;
    if (usable(&w->cur, now) && w->staged_count == 0) {
        *out_len = seal_data(w, now, ip, len, out);
        return PROVEN_OK;
    }
    if (w->staged_count == RS_WG_STAGED) {                  /* the oldest goes, as in WireGuard */
        wipe(w->staged[w->staged_head], RS_WG_MAX_PACKET);
        w->staged_head = (w->staged_head + 1u) % RS_WG_STAGED;
        w->staged_count--;
        w->stats.drops[RS_WG_DROP_STAGED]++;
    }
    size_t slot = (w->staged_head + w->staged_count) % RS_WG_STAGED;
    memcpy(w->staged[slot], ip, len);
    w->staged_len[slot] = (uint16_t)len;
    w->staged_count++;
    if (!usable(&w->cur, now)) w->want_handshake = true;
    return PROVEN_OK;
}

static void drop_staged(rs_wg_t *w) {
    while (w->staged_count) {
        wipe(w->staged[w->staged_head], RS_WG_MAX_PACKET);
        w->staged_head = (w->staged_head + 1u) % RS_WG_STAGED;
        w->staged_count--;
        w->stats.drops[RS_WG_DROP_STAGED]++;
    }
}

size_t rs_wg_poll(rs_wg_t *w, int64_t now, uint8_t *out, size_t cap) {
    if (cap < RS_WG_MAX_DATAGRAM) return 0;
    if (w->cur.valid && now - w->cur.born >= 3 * RS_WG_REJECT_AFTER_TIME) {
        wipe_keypair(&w->cur);
        wipe_keypair(&w->prev);
    }
    if (w->prev.valid && now - w->prev.born >= RS_WG_REJECT_AFTER_TIME) wipe_keypair(&w->prev);
    if (w->unanswered_since && now - w->unanswered_since >= RS_WG_KEEPALIVE_TIMEOUT + RS_WG_REKEY_TIMEOUT) {
        w->unanswered_since = 0;                           /* data sent, nothing back for 15 s */
        w->want_handshake = true;
    }
    if (w->want_handshake) {
        if (w->attempt_start == 0) w->attempt_start = now ? now : 1;
        if (now - w->attempt_start >= RS_WG_REKEY_ATTEMPT_TIME) {
            w->want_handshake = false;
            w->attempt_start = 0;
            wipe_handshake(w);
            drop_staged(w);
            w->stats.gave_up++;
        } else if (now >= w->hs_retry_at) {                 /* at most one per REKEY_TIMEOUT */
            size_t n = build_initiation(w, now, out);
            if (n) return n;
        }
    }
    if (!usable(&w->cur, now)) return 0;
    if (w->staged_count) {
        size_t slot = w->staged_head;
        size_t n = seal_data(w, now, w->staged[slot], w->staged_len[slot], out);
        wipe(w->staged[slot], RS_WG_MAX_PACKET);
        w->staged_head = (w->staged_head + 1u) % RS_WG_STAGED;
        w->staged_count--;
        return n;
    }
    if (w->confirm_pending) return seal_data(w, now, nullptr, 0, out);
    if (w->ack_due_since && now - w->ack_due_since >= RS_WG_KEEPALIVE_TIMEOUT) return seal_data(w, now, nullptr, 0, out);
    if (w->persistent_keepalive && now - w->last_sent >= w->persistent_keepalive) return seal_data(w, now, nullptr, 0, out);
    return 0;
}

static rs_wg_rx_t drop(rs_wg_t *w, rs_wg_drop_t why) {
    w->stats.drops[why]++;
    return RS_WG_RX_DROPPED;
}

static rs_wg_rx_t on_response(rs_wg_t *w, int64_t now, const uint8_t *msg) {
    if (!w->hs_pending || get32(msg + 8) != w->hs_idx) return drop(w, RS_WG_DROP_INDEX);
    uint8_t m[16];
    mac16(m, w->mac1_self, 32, msg, 60);
    if (!proven_mem_equal_ct(mv(m, 16), mv(msg + 60, 16))) return drop(w, RS_WG_DROP_MAC1);

    uint8_t c[32], h[32], dh[32], out[96], empty[1];
    const uint8_t *e_r = msg + 12;
    memcpy(c, w->hs_c, 32);
    memcpy(h, w->hs_h, 32);
    kdf(c, 1, c, e_r, 32);
    hash2(h, h, 32, e_r, 32);
    bool ok = proven_is_ok(proven_x25519(dh, w->hs_e_priv, e_r));
    if (ok) {
        kdf(c, 1, c, dh, 32);
        ok = proven_is_ok(proven_x25519(dh, w->s_priv, e_r));
    }
    if (ok) {
        kdf(c, 1, c, dh, 32);
        kdf(out, 3, c, w->psk, 32);                         /* C || T || k */
        memcpy(c, out, 32);
        hash2(h, h, 32, out + 32, 32);
        ok = aead_open(out + 64, 0, msg + 44, 0, h, 32, empty);
    }
    if (!ok) {
        wipe(c, 32); wipe(h, 32); wipe(dh, 32); wipe(out, 96);
        return drop(w, RS_WG_DROP_AUTH);
    }
    kdf(out, 2, c, nullptr, 0);                             /* T_send || T_recv */

    wipe_keypair(&w->prev);
    w->prev = w->cur;
    memset(&w->cur, 0, sizeof w->cur);
    w->cur.valid = true;
    w->cur.local_idx = w->hs_idx;
    w->cur.remote_idx = get32(msg + 4);
    memcpy(w->cur.send_key, out, 32);
    memcpy(w->cur.recv_key, out + 32, 32);
    w->cur.born = now;
    wipe(c, 32); wipe(h, 32); wipe(dh, 32); wipe(out, 96);

    wipe_handshake(w);
    w->want_handshake = false;
    w->attempt_start = 0;
    w->confirm_pending = true;                              /* the initiator speaks first */
    w->last_auth_recv = now;
    w->unanswered_since = 0;
    w->stats.handshakes++;
    w->stats.last_handshake = now ? now : 1;
    return RS_WG_RX_HANDSHAKE;
}

static rs_wg_rx_t on_cookie(rs_wg_t *w, int64_t now, const uint8_t *msg) {
    if (!w->hs_pending || get32(msg + 4) != w->hs_idx) return drop(w, RS_WG_DROP_INDEX);
    uint8_t cookie[16];
    if (!proven_is_ok(proven_xchacha20_poly1305_open(w->cookie_key, msg + 8, mv(w->hs_mac1, 16), mv(msg + 32, 16),
                                                     msg + 48, cookie)))
        return drop(w, RS_WG_DROP_AUTH);
    memcpy(w->cookie, cookie, 16);
    wipe(cookie, 16);
    w->cookie_at = now;
    w->has_cookie = true;
    w->stats.cookies++;
    return RS_WG_RX_COOKIE;
}

static bool replay_ok(const rs_wg_keypair_t *k, uint64_t ctr) {
    if (ctr >= k->recv_top) return true;
    if (k->recv_top - 1u - ctr >= RS_WG_WINDOW) return false;
    return (k->bitmap[(ctr % RS_WG_WINDOW) / 64u] & ((uint64_t)1 << (ctr % 64u))) == 0;
}

static void replay_mark(rs_wg_keypair_t *k, uint64_t ctr) {
    if (ctr >= k->recv_top) {
        if (ctr - k->recv_top >= RS_WG_WINDOW) {
            memset(k->bitmap, 0, sizeof k->bitmap);
        } else {
            for (uint64_t c = k->recv_top; c <= ctr; ++c)
                k->bitmap[(c % RS_WG_WINDOW) / 64u] &= ~((uint64_t)1 << (c % 64u));
        }
        k->recv_top = ctr + 1u;
    }
    k->bitmap[(ctr % RS_WG_WINDOW) / 64u] |= (uint64_t)1 << (ctr % 64u);
}

static rs_wg_rx_t on_data(rs_wg_t *w, int64_t now, const uint8_t *msg, size_t len, uint8_t *ip_out, size_t cap,
                          size_t *ip_len) {
    uint32_t idx = get32(msg + 4);
    uint64_t ctr = get64(msg + 8);
    rs_wg_keypair_t *k = (w->cur.valid && w->cur.local_idx == idx)     ? &w->cur
                       : (w->prev.valid && w->prev.local_idx == idx) ? &w->prev
                                                                       : nullptr;
    if (!k) return drop(w, RS_WG_DROP_INDEX);
    if (now - k->born >= RS_WG_REJECT_AFTER_TIME || ctr >= RS_WG_REJECT_AFTER_MESSAGES) return drop(w, RS_WG_DROP_EXPIRED);
    if (!replay_ok(k, ctr)) return drop(w, RS_WG_DROP_REPLAY);
    size_t clen = len - RS_WG_DATA_OVERHEAD;
    if (cap < clen) return drop(w, RS_WG_DROP_SHORT);
    if (!aead_open(k->recv_key, ctr, msg + 16, clen, nullptr, 0, ip_out)) return drop(w, RS_WG_DROP_AUTH);
    replay_mark(k, ctr);
    w->last_auth_recv = now;
    w->unanswered_since = 0;
    if (k == &w->cur && !k->rekey_asked &&
        now - k->born >= RS_WG_REJECT_AFTER_TIME - RS_WG_KEEPALIVE_TIMEOUT - RS_WG_REKEY_TIMEOUT) {
        k->rekey_asked = true;                             /* the session is about to expire */
        w->want_handshake = true;
    }
    if (clen == 0) {
        w->stats.keepalives_received++;
        return RS_WG_RX_KEEPALIVE;
    }
    size_t tot = clen >= 20 ? ((size_t)ip_out[2] << 8 | ip_out[3]) : 0;
    if ((ip_out[0] >> 4) != 4 || (ip_out[0] & 15u) < 5 || tot < 20 || tot > clen) {
        wipe(ip_out, clen);
        return drop(w, RS_WG_DROP_INNER);
    }
    if (w->ack_due_since == 0) w->ack_due_since = now ? now : 1;
    w->stats.rx_packets++;
    w->stats.rx_bytes += tot;
    *ip_len = tot;
    return RS_WG_RX_DATA;
}

rs_wg_rx_t rs_wg_recv(rs_wg_t *w, int64_t now, const uint8_t *msg, size_t len, uint8_t *ip_out, size_t cap,
                      size_t *ip_len) {
    if (ip_len) *ip_len = 0;
    if (!msg || len < 4) return drop(w, RS_WG_DROP_SHORT);
    if (msg[1] || msg[2] || msg[3]) return drop(w, RS_WG_DROP_TYPE);
    switch (msg[0]) {
    case TYPE_RESP:
        return len == RS_WG_RESP_LEN ? on_response(w, now, msg) : drop(w, RS_WG_DROP_SHORT);
    case TYPE_COOKIE:
        return len == RS_WG_COOKIE_LEN ? on_cookie(w, now, msg) : drop(w, RS_WG_DROP_SHORT);
    case TYPE_DATA:
        if (len < RS_WG_DATA_OVERHEAD || !ip_out || !ip_len)
            return drop(w, RS_WG_DROP_SHORT);
        return on_data(w, now, msg, len, ip_out, cap, ip_len);
    case TYPE_INIT:
        /* Never answered (we are not a responder), but it says the peer has data and no session:
         * after a long idle both sessions expired and only we can start one. Rate-limited by
         * REKEY_TIMEOUT, so a forged one costs at most an initiation every 5 s. */
        if (len == RS_WG_INIT_LEN && !w->hs_pending &&
            (!usable(&w->cur, now) || now - w->cur.born >= RS_WG_REKEY_AFTER_TIME))
            w->want_handshake = true;
        return drop(w, RS_WG_DROP_TYPE);
    default:
        return drop(w, RS_WG_DROP_TYPE);
    }
}
