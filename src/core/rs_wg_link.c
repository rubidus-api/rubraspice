/* SPDX-License-Identifier: MIT */
/* rs_wg_link: rs_wg over UDP as an rs_tunnel link (plan wg-tunnel P1). See rs_wg_link.h. */
#include "rs_wg_link.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

struct rs_wg_link {
    proven_allocator_t alloc;
    proven_mutex_t mu;
    rs_wg_t wg;                                    /* under mu */
    rs_wg_conf_t allow;                            /* AllowedIPs only: keys wiped */
    proven_net_udp_t udp;
    proven_net_addr_t ep;
    rs_wg_link_log_fn log;
    void *log_ctx;
    uint32_t loss;
    uint64_t rng;
    uint64_t foreign, not_allowed, udp_errors, lost;   /* under mu */
    int64_t last_rtt;
    uint64_t seen_handshakes, seen_gave_up, seen_cookies, seen_auth, seen_mac1;
    uint8_t tx[RS_WG_MAX_DATAGRAM];                /* under mu */
    uint8_t rx[RS_WG_MAX_DATAGRAM + 64];           /* the receiving thread only */
};

typedef struct {
    char text[3][160];
    const char *level[3];
    int n;
} events_t;

static int64_t now_ns(void) {
    return (int64_t)proven_time_monotonic_now();
}

static bool lose(rs_wg_link_t *l) {
    if (!l->loss) return false;
    l->rng = l->rng * 6364136223846793005ull + 1442695040888963407ull;
    if ((uint32_t)(l->rng >> 33) % 1000u >= l->loss) return false;
    l->lost++;
    return true;
}

static void udp_out(rs_wg_link_t *l, size_t n) {
    if (lose(l)) return;
    proven_err_t e = proven_net_udp_send_to(&l->udp, l->ep, (proven_mem_view_t){ .ptr = l->tx, .size = n },
                                            PROVEN_NET_DONT_WAIT);
    if (!proven_is_ok(e)) l->udp_errors++;      /* a full send buffer loses it, as a link would */
}

static void flush_locked(rs_wg_link_t *l) {
    size_t n;
    while ((n = rs_wg_poll(&l->wg, now_ns(), l->tx, sizeof l->tx)) != 0) udp_out(l, n);
}

static void add(events_t *ev, const char *level, const char *text) {
    if (ev->n >= 3) return;
    ev->level[ev->n] = level;
    snprintf(ev->text[ev->n], sizeof ev->text[0], "%s", text);
    ev->n++;
}

/* Turns counter changes into log lines; mu held. */
static void collect_locked(rs_wg_link_t *l, events_t *ev) {
    const rs_wg_stats_t *s = &l->wg.stats;
    char b[160];
    if (s->handshakes != l->seen_handshakes) {
        l->seen_handshakes = s->handshakes;
        if (s->handshakes == 1)
            snprintf(b, sizeof b, "[Tunnel] WireGuard handshake done (round trip %u ms)", (unsigned)(l->last_rtt / 1000000));
        else
            snprintf(b, sizeof b, "[Tunnel] WireGuard session renewed (handshake %" PRIu64 ", round trip %u ms)",
                     s->handshakes, (unsigned)(l->last_rtt / 1000000));
        add(ev, "INFO", b);
    }
    if (s->gave_up != l->seen_gave_up) {
        l->seen_gave_up = s->gave_up;
        add(ev, "ERROR", "[Tunnel] No WireGuard handshake response for 90 s: check the endpoint, the keys and the peer");
    }
    if (s->cookies != l->seen_cookies) {
        if (l->seen_cookies == 0) add(ev, "WARN", "[Tunnel] The WireGuard peer is under load (cookie reply)");
        l->seen_cookies = s->cookies;
    }
    if (s->drops[RS_WG_DROP_AUTH] && !l->seen_auth) {
        l->seen_auth = 1;
        add(ev, "WARN", "[Tunnel] Dropped a WireGuard message that failed authentication (more are counted in Session Info)");
    }
    if (s->drops[RS_WG_DROP_MAC1] && !l->seen_mac1) {
        l->seen_mac1 = 1;
        add(ev, "WARN", "[Tunnel] Dropped a WireGuard response with a wrong mac1 (is the peer's public key right?)");
    }
}

static void emit(rs_wg_link_t *l, const events_t *ev) {
    if (!l->log) return;
    for (int i = 0; i < ev->n; ++i) l->log(l->log_ctx, ev->level[i], ev->text[i]);
}

static proven_result_size_t link_recv(void *ctx, uint8_t *buf, size_t cap, proven_net_deadline_t until) {
    rs_wg_link_t *l = ctx;
    uint32_t failed = 0;                            /* receives in a row that failed at once */
    for (;;) {
        if (failed > 8u) proven_time_sleep(5u);     /* a socket that only fails must not take the CPU */
        proven_mutex_lock(&l->mu);
        flush_locked(l);
        proven_mutex_unlock(&l->mu);
        int64_t now = now_ns();
        if (now >= until) return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT };
        proven_net_deadline_t dl = until - now > 20 * 1000000ll ? now + 20 * 1000000ll : until;   /* timers */
        proven_net_addr_t from;
        proven_result_size_t r = proven_net_udp_recv_from(&l->udp, (proven_mem_mut_t){ .ptr = l->rx, .size = sizeof l->rx },
                                                          &from, dl);
        if (r.err == PROVEN_ERR_TIMEOUT) { failed = 0; continue; }
        if (!proven_is_ok(r.err)) {                 /* e.g. ICMP unreachable on Windows; oversize */
            proven_mutex_lock(&l->mu);
            l->udp_errors++;
            proven_mutex_unlock(&l->mu);
            failed++;
            continue;
        }
        failed = 0;
        proven_mutex_lock(&l->mu);
        if (!proven_net_addr_eq(&from, &l->ep)) {
            l->foreign++;
            proven_mutex_unlock(&l->mu);
            continue;
        }
        if (lose(l)) {
            proven_mutex_unlock(&l->mu);
            continue;
        }
        size_t ip_len = 0;
        int64_t t = now_ns();
        int64_t sent = l->wg.hs_sent;
        rs_wg_rx_t rx = rs_wg_recv(&l->wg, t, l->rx, r.value, buf, cap, &ip_len);
        if (rx == RS_WG_RX_HANDSHAKE) l->last_rtt = t - sent;
        bool take = rx == RS_WG_RX_DATA;
        if (take && !rs_wg_conf_allows(&l->allow, (uint32_t)buf[12] << 24 | (uint32_t)buf[13] << 16 |
                                                      (uint32_t)buf[14] << 8 | buf[15])) {
            l->not_allowed++;                       /* cryptokey routing: not from this peer's networks */
            proven_mem_wipe((proven_mem_mut_t){ .ptr = buf, .size = ip_len });
            take = false;
        }
        events_t ev = { 0 };
        collect_locked(l, &ev);
        flush_locked(l);
        proven_mutex_unlock(&l->mu);
        emit(l, &ev);
        if (take) return (proven_result_size_t){ .err = PROVEN_OK, .value = ip_len };
    }
}

static proven_err_t link_send(void *ctx, const uint8_t *pkt, size_t len) {
    rs_wg_link_t *l = ctx;
    proven_mutex_lock(&l->mu);
    size_t n = 0;
    if (proven_is_ok(rs_wg_send(&l->wg, now_ns(), pkt, len, l->tx, sizeof l->tx, &n)) && n) udp_out(l, n);
    flush_locked(l);                                 /* an initiation when the packet was staged */
    proven_mutex_unlock(&l->mu);
    return PROVEN_OK;
}

proven_err_t rs_wg_link_open(proven_allocator_t alloc, const rs_wg_link_options_t *o, rs_wg_link_t **out) {
    if (out) *out = nullptr;
    if (!proven_alloc_is_valid(alloc) || !o || !o->conf || !out) return PROVEN_ERR_INVALID_ARG;
    if (o->endpoint.family != PROVEN_NET_FAMILY_IPV4) return PROVEN_ERR_UNSUPPORTED;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_wg_link_t), _Alignof(rs_wg_link_t));
    if (!proven_is_ok(m.err)) return m.err;
    rs_wg_link_t *l = (rs_wg_link_t *)(void *)m.value.ptr;
    memset(l, 0, sizeof *l);
    l->alloc = alloc;
    l->ep = o->endpoint;
    l->log = o->log;
    l->log_ctx = o->log_ctx;
    l->loss = o->loss_permille > 1000u ? 1000u : o->loss_permille;
    l->rng = 0x9E3779B97F4A7C15ull;

    /* A keepalive floor while the tunnel exists: without one, after 180 s of silence both sides'
     * sessions are gone and, behind NAT, the peer cannot reach us to start a new one (D13). */
    uint16_t ka = o->conf->persistent_keepalive ? o->conf->persistent_keepalive : RS_WG_LINK_DEFAULT_KEEPALIVE;
    rs_wg_keys_t k = { .persistent_keepalive = ka, .mtu = o->conf->mtu };
    memcpy(k.private_key, o->conf->private_key, 32);
    memcpy(k.peer_public_key, o->conf->peer_public_key, 32);
    if (o->conf->has_preshared_key) memcpy(k.preshared_key, o->conf->preshared_key, 32);
    rs_wg_env_t env = o->env.random ? o->env : rs_wg_env_system();
    proven_err_t err = rs_wg_init(&l->wg, &k, env, now_ns());
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&k, .size = sizeof k });
    l->allow = *o->conf;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = l->allow.private_key, .size = sizeof l->allow.private_key });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = l->allow.preshared_key, .size = sizeof l->allow.preshared_key });
    if (proven_is_ok(err)) err = proven_mutex_init(&l->mu);
    if (proven_is_ok(err)) {
        err = proven_net_udp_open(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), &l->udp, nullptr);
        if (!proven_is_ok(err)) proven_mutex_destroy(&l->mu);
    }
    if (!proven_is_ok(err)) {
        rs_wg_wipe(&l->wg);
        alloc.free_fn(alloc.ctx, l);
        return err;
    }
    *out = l;
    return PROVEN_OK;
}

proven_err_t rs_wg_link_handshake(rs_wg_link_t *l, proven_net_deadline_t until, bool (*cancelled)(void *ctx),
                                  void *cancel_ctx) {
    proven_mutex_lock(&l->mu);
    rs_wg_start(&l->wg, now_ns());
    proven_mutex_unlock(&l->mu);
    uint8_t scratch[RS_WG_MAX_DATAGRAM];
    for (;;) {
        proven_mutex_lock(&l->mu);
        bool ready = rs_wg_ready(&l->wg, now_ns());
        bool trying = rs_wg_trying(&l->wg);
        proven_mutex_unlock(&l->mu);
        if (ready) return PROVEN_OK;
        if (!trying) return PROVEN_ERR_TIMEOUT;     /* REKEY_ATTEMPT_TIME passed */
        if (cancelled && cancelled(cancel_ctx)) return PROVEN_ERR_CANCELLED;
        int64_t now = now_ns();
        if (now >= until) return PROVEN_ERR_TIMEOUT;
        proven_net_deadline_t dl = until - now > 50 * 1000000ll ? now + 50 * 1000000ll : until;
        proven_result_size_t r = link_recv(l, scratch, sizeof scratch, dl);
        if (proven_is_ok(r.err)) proven_mem_wipe((proven_mem_mut_t){ .ptr = scratch, .size = r.value });
    }
}

rs_tunnel_link_t rs_wg_link_as_tunnel(rs_wg_link_t *l) {
    return (rs_tunnel_link_t){ .ctx = l, .send_fn = link_send, .recv_fn = link_recv };
}

void rs_wg_link_stats(rs_wg_link_t *l, rs_wg_link_stats_t *out) {
    proven_mutex_lock(&l->mu);
    out->wg = l->wg.stats;
    out->foreign = l->foreign;
    out->not_allowed = l->not_allowed;
    out->udp_errors = l->udp_errors;
    out->lost = l->lost;
    out->last_rtt_ns = l->last_rtt;
    out->ready = rs_wg_ready(&l->wg, now_ns());
    out->keepalive_s = (uint32_t)(l->wg.persistent_keepalive / RS_WG_SEC);
    proven_mutex_unlock(&l->mu);
}

void rs_wg_link_close(rs_wg_link_t *l) {
    if (!l) return;
    (void)proven_net_udp_close(&l->udp);
    proven_mutex_destroy(&l->mu);
    rs_wg_wipe(&l->wg);
    rs_wg_conf_wipe(&l->allow);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = l->tx, .size = sizeof l->tx });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = l->rx, .size = sizeof l->rx });
    proven_allocator_t a = l->alloc;
    a.free_fn(a.ctx, l);
}
