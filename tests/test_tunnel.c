/* SPDX-License-Identifier: MIT */
/* rs_tunnel and the SPICE link over it (plan wg-tunnel P3, R5.3).
 *
 * The link is an in-memory pair with optional loss. On its far side runs a test TCP peer of
 * its own (go-back-N, in-order receive, several connections, packets built by
 * test_tcp_pkt.h), and over that peer a mock SPICE server. The client side is the real
 * rs_spice_channel_connect() path with `tunnel` set. */
#include "test_tunnel.h"

#include "rs_dns.h"
#include "rs_spice_conn.h"
#include "rs_tunnel.h"
#include "rs_wire.h"
#include "test_p1.h"
#include "test_tcp_pkt.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TT_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "test_tunnel: assertion failed at %s:%d: %s\n",        \
                    __FILE__, __LINE__, #expr);                                    \
            return 1;                                                              \
        }                                                                          \
    } while (0)

#define CLIENT_IP 0x0A000002u
#define SERVER_IP 0x0A000001u
enum { SPORT = 5900, TT_MTU = 1420, PEER_CONNS = 24, PEER_BUF = 512 * 1024 };

static uint64_t ms_now(void) { return (uint64_t)proven_time_monotonic_now() / 1000000u; }

/* ---- the link: two packet queues, loss applied on the way in ---- */

typedef struct { uint8_t b[1600]; size_t n; } lpkt_t;
typedef struct { lpkt_t v[2048]; size_t head, len; } lq_t;
typedef struct {
    proven_mutex_t mu;
    proven_cond_t cv;
    lq_t to_peer, to_client;
    uint32_t loss_pct;
    uint64_t rng;
    uint64_t dropped;
} tlink_t;

static bool lq_push(tlink_t *l, lq_t *q, const uint8_t *p, size_t n) {
    proven_mutex_lock(&l->mu);
    l->rng ^= l->rng << 13; l->rng ^= l->rng >> 7; l->rng ^= l->rng << 17;
    bool drop = (l->rng % 100u) < l->loss_pct || q->len == 2048 || n > sizeof q->v[0].b;
    if (drop) l->dropped++;
    else {
        lpkt_t *e = &q->v[(q->head + q->len++) % 2048];
        memcpy(e->b, p, n);
        e->n = n;
        proven_cond_broadcast(&l->cv);
    }
    proven_mutex_unlock(&l->mu);
    return !drop;
}

static proven_result_size_t lq_pop(tlink_t *l, lq_t *q, uint8_t *buf, size_t cap, proven_net_deadline_t until) {
    proven_mutex_lock(&l->mu);
    while (q->len == 0) {
        if (proven_time_monotonic_now() >= until) { proven_mutex_unlock(&l->mu); return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT }; }
        (void)proven_cond_wait_until(&l->cv, &l->mu, until);
    }
    lpkt_t *e = &q->v[q->head];
    q->head = (q->head + 1) % 2048;
    q->len--;
    size_t n = e->n < cap ? e->n : cap;
    memcpy(buf, e->b, n);
    proven_mutex_unlock(&l->mu);
    return (proven_result_size_t){ .err = PROVEN_OK, .value = n };
}

static proven_err_t client_send(void *ctx, const uint8_t *pkt, size_t len) {
    tlink_t *l = ctx;
    (void)lq_push(l, &l->to_peer, pkt, len);
    return PROVEN_OK;
}
static proven_result_size_t client_recv(void *ctx, uint8_t *buf, size_t cap, proven_net_deadline_t until) {
    tlink_t *l = ctx;
    return lq_pop(l, &l->to_client, buf, cap, until);
}

/* ---- the test TCP peer ---- */

typedef struct tpeer tpeer_t;
typedef struct {
    tpeer_t *p;
    bool used, established, accepted, eof, reset, closing, fin_sent, fin_acked;
    uint16_t cport;
    uint32_t iss, irs;
    uint32_t rcv_off;                 /* bytes received in order */
    uint8_t *rx; size_t rx_head;      /* rx[rx_head .. rcv_off) unread */
    uint8_t *tx; size_t tx_len;       /* bytes written by the server */
    uint32_t una, nxt;                /* offsets into tx */
    uint32_t cwnd;                    /* the client's window, bytes */
    uint64_t progress_at;
} pconn_t;

struct tpeer {
    tlink_t *l;
    proven_mutex_t mu;
    proven_cond_t cv;
    proven_thread_t th;
    bool stop;
    pconn_t c[PEER_CONNS];
    uint64_t rng;
};

static void peer_out(tpeer_t *p, pconn_t *c, uint8_t flags, uint32_t seq_off, const uint8_t *d, size_t n, bool syn) {
    uint8_t b[1600];
    uint32_t seq = syn ? c->iss : c->iss + 1u + seq_off;
    size_t len = mk(b, SERVER_IP, CLIENT_IP, SPORT, c->cport, flags, seq, c->irs + 1u + c->rcv_off + (c->eof ? 1u : 0u),
                    512, d, n, syn ? 2 : 0);                  /* SACK-permitted: SACK blocks reach the peer */
    (void)lq_push(p->l, &p->l->to_client, b, len);
}

static void conn_drop(pconn_t *c) {
    free(c->rx); free(c->tx);
    tpeer_t *p = c->p;
    *c = (pconn_t){ .p = p };
}

/* Peer lock held. */
static void peer_input(tpeer_t *p, const uint8_t *b, size_t n, uint64_t now) {
    pkt_t k = parse(b, n);
    if (!k.ip_ok || !k.tcp_ok || k.dst != SERVER_IP) return;
    pconn_t *c = nullptr;
    for (int i = 0; i < PEER_CONNS; ++i) if (p->c[i].used && p->c[i].cport == k.sport) c = &p->c[i];
    if (k.flags & RST) { if (c) { c->reset = true; c->eof = false; } return; }
    if (k.flags & SYN) {
        if (k.dport != SPORT) {                                  /* nobody listens: refuse */
            uint8_t r[64];
            size_t rl = mk(r, SERVER_IP, CLIENT_IP, k.dport, k.sport, RST | ACK, 0, k.seq + 1u, 0, nullptr, 0, false);
            (void)lq_push(p->l, &p->l->to_client, r, rl);
            return;
        }
        if (!c) {
            for (int i = 0; i < PEER_CONNS && !c; ++i) if (!p->c[i].used) c = &p->c[i];
            if (!c) return;
            p->rng ^= p->rng << 13; p->rng ^= p->rng >> 7; p->rng ^= p->rng << 17;
            *c = (pconn_t){ .p = p, .used = true, .cport = k.sport, .irs = k.seq, .iss = (uint32_t)p->rng,
                            .rx = malloc(PEER_BUF), .tx = malloc(PEER_BUF), .progress_at = now };
        }
        peer_out(p, c, SYN | ACK, 0, nullptr, 0, true);
        return;
    }
    if (!c) return;
    if (k.flags & ACK) {
        if (!c->established && k.ack == c->iss + 1u) { c->established = true; proven_cond_broadcast(&p->cv); }
        uint32_t a = k.ack - (c->iss + 1u);
        if (c->fin_sent && a == c->tx_len + 1u) { c->fin_acked = true; a = (uint32_t)c->tx_len; }
        if (a > c->una && a <= c->nxt) { c->una = a; c->progress_at = now; proven_cond_broadcast(&p->cv); }
        c->cwnd = (uint32_t)k.win << RS_UTCP_RCV_WS;
    }
    uint32_t off = k.seq - (c->irs + 1u);
    bool reply = false;
    if (k.len) {
        reply = true;
        if (off == c->rcv_off && !c->eof && c->rcv_off + k.len <= PEER_BUF) {
            memcpy(c->rx + c->rcv_off, k.data, k.len);
            c->rcv_off += (uint32_t)k.len;
            proven_cond_broadcast(&p->cv);
        }
    }
    if ((k.flags & FIN) && off + k.len == c->rcv_off && !c->eof) { c->eof = true; reply = true; proven_cond_broadcast(&p->cv); }
    if (reply) peer_out(p, c, ACK, c->nxt, nullptr, 0, false);
}

/* Peer lock held. */
static void peer_send(tpeer_t *p, uint64_t now) {
    for (int i = 0; i < PEER_CONNS; ++i) {
        pconn_t *c = &p->c[i];
        if (!c->used || !c->established || c->reset) continue;
        bool outstanding = c->una < c->nxt || (c->fin_sent && !c->fin_acked);
        if (outstanding && now - c->progress_at > 200) { c->nxt = c->una; c->fin_sent = false; c->progress_at = now; }
        uint32_t lim = c->cwnd < 48000u ? c->cwnd : 48000u;
        while (c->nxt < c->tx_len && c->nxt - c->una < lim) {
            uint32_t n = (uint32_t)c->tx_len - c->nxt;
            if (n > 1200u) n = 1200u;
            if (n > lim - (c->nxt - c->una)) n = lim - (c->nxt - c->una);
            peer_out(p, c, ACK | PSH, c->nxt, c->tx + c->nxt, n, false);
            if (c->una == c->nxt) c->progress_at = now;
            c->nxt += n;
        }
        if (c->closing && !c->fin_sent && c->nxt == c->tx_len) {
            peer_out(p, c, ACK | FIN, c->nxt, nullptr, 0, false);
            c->fin_sent = true;
            c->progress_at = now;
        }
    }
}

static void peer_thread(void *ctx) {
    tpeer_t *p = ctx;
    uint8_t b[1600];
    for (;;) {
        proven_mutex_lock(&p->mu);
        bool stop = p->stop;
        proven_mutex_unlock(&p->mu);
        if (stop) return;
        proven_result_size_t r = lq_pop(p->l, &p->l->to_peer, b, sizeof b, proven_net_deadline_in(5));
        proven_mutex_lock(&p->mu);
        uint64_t now = ms_now();
        if (proven_is_ok(r.err)) peer_input(p, b, r.value, now);
        peer_send(p, now);
        proven_mutex_unlock(&p->mu);
    }
}

/* Server-side transport over one peer connection. */
static proven_result_size_t pc_read(void *ctx, proven_mem_mut_t d, proven_net_deadline_t until) {
    pconn_t *c = ctx;
    tpeer_t *p = c->p;
    proven_mutex_lock(&p->mu);
    proven_result_size_t r = { .err = PROVEN_ERR_TIMEOUT };
    for (;;) {
        size_t avail = c->rcv_off - c->rx_head;
        if (avail) {
            size_t n = avail < d.size ? avail : d.size;
            memcpy(d.ptr, c->rx + c->rx_head, n);
            c->rx_head += n;
            r = (proven_result_size_t){ .err = PROVEN_OK, .value = n };
            break;
        }
        if (c->reset) { r.err = PROVEN_ERR_RESET; break; }
        if (c->eof) { r.err = PROVEN_ERR_EOF; break; }
        if (proven_time_monotonic_now() >= until) break;
        (void)proven_cond_wait_until(&p->cv, &p->mu, until);
    }
    proven_mutex_unlock(&p->mu);
    return r;
}
static proven_result_size_t pc_write(void *ctx, proven_mem_view_t s, proven_net_deadline_t until) {
    pconn_t *c = ctx;
    (void)until;
    proven_mutex_lock(&c->p->mu);
    size_t n = PEER_BUF - c->tx_len < s.size ? PEER_BUF - c->tx_len : s.size;
    memcpy(c->tx + c->tx_len, s.ptr, n);
    c->tx_len += n;
    peer_send(c->p, ms_now());
    proven_mutex_unlock(&c->p->mu);
    return (proven_result_size_t){ .err = n ? PROVEN_OK : PROVEN_ERR_NOMEM, .value = n };
}
static proven_err_t pc_close(void *ctx) {
    pconn_t *c = ctx;
    proven_mutex_lock(&c->p->mu);
    c->closing = true;
    peer_send(c->p, ms_now());
    proven_mutex_unlock(&c->p->mu);
    return PROVEN_OK;
}

static bool peer_accept(tpeer_t *p, uint32_t ms, proven_transport_t *out) {
    proven_net_deadline_t until = proven_net_deadline_in(ms);
    proven_mutex_lock(&p->mu);
    bool ok = false;
    for (;;) {
        for (int i = 0; i < PEER_CONNS && !ok; ++i) {
            pconn_t *c = &p->c[i];
            if (c->used && c->established && !c->accepted) {
                c->accepted = true;
                *out = (proven_transport_t){ .ctx = c, .read_fn = pc_read, .write_fn = pc_write, .close_fn = pc_close };
                ok = true;
            }
        }
        if (ok || proven_time_monotonic_now() >= until) break;
        (void)proven_cond_wait_until(&p->cv, &p->mu, until);
    }
    proven_mutex_unlock(&p->mu);
    return ok;
}

typedef struct {
    tlink_t link;
    tpeer_t peer;
    rs_tunnel_t *tun;
} rig_t;

static rig_t *rig_up(uint32_t loss_pct) {
    rig_t *r = calloc(1, sizeof *r);
    if (!r) return nullptr;
    r->link.loss_pct = loss_pct;
    r->link.rng = 0x51ED2701u;
    r->peer.l = &r->link;
    r->peer.rng = 0xC0FFEEu;
    if (!proven_is_ok(proven_mutex_init(&r->link.mu)) || !proven_is_ok(proven_cond_init(&r->link.cv)) ||
        !proven_is_ok(proven_mutex_init(&r->peer.mu)) || !proven_is_ok(proven_cond_init(&r->peer.cv)) ||
        !proven_is_ok(proven_thread_create(&r->peer.th, nullptr, peer_thread, &r->peer))) {
        free(r);
        return nullptr;
    }
    rs_tunnel_link_t l = { .ctx = &r->link, .send_fn = client_send, .recv_fn = client_recv };
    if (!proven_is_ok(rs_tunnel_start(proven_heap_allocator(), CLIENT_IP, TT_MTU, l, &r->tun))) return nullptr;
    return r;
}

static void rig_down(rig_t *r) {
    rs_tunnel_stop(r->tun);
    proven_mutex_lock(&r->peer.mu);
    r->peer.stop = true;
    proven_mutex_unlock(&r->peer.mu);
    (void)proven_thread_join(&r->peer.th);
    for (int i = 0; i < PEER_CONNS; ++i) if (r->peer.c[i].used) conn_drop(&r->peer.c[i]);
    proven_cond_destroy(&r->peer.cv); proven_mutex_destroy(&r->peer.mu);
    proven_cond_destroy(&r->link.cv); proven_mutex_destroy(&r->link.mu);
    free(r);
}

/* ---- the mock SPICE server: link, auth, MAIN_INIT, then an echo of one big message ---- */

enum { BIG = 200 * 1024 };

typedef struct {
    tpeer_t *peer;
    int conns;              /* connections to serve */
    bool big;               /* after MAIN_INIT: receive one BIG message, send it back */
    proven_tls_config_t *tls;   /* non-null: TLS server over the peer connection */
    int served;
    proven_thread_t th;
} mock_t;

static void mock_thread(void *ctx) {
    mock_t *m = ctx;
    for (int i = 0; i < m->conns; ++i) {
        proven_transport_t t;
        if (!peer_accept(m->peer, 10000, &t)) return;
        proven_net_deadline_t until = proven_net_deadline_in(20000);
        if (m->tls) {
            proven_transport_t tt;
            if (!proven_is_ok(proven_tls_transport_server(t, m->tls, until, &tt))) return;
            t = tt;
        }
        uint8_t lm[38], rep[202], mech[4], cipher[128], ok[4];
        if (!proven_is_ok(rs_read_exact(t, lm, sizeof lm, until))) return;
        size_t rl = build_link_reply(rep, sizeof rep, 0u, 0x0bu, 0u);
        if (!proven_is_ok(rs_write_all(t, rep, rl, until))) return;
        if (!proven_is_ok(rs_read_exact(t, mech, 4, until)) || !proven_is_ok(rs_read_exact(t, cipher, 128, until))) return;
        rs_put_u32_le(ok, 0u);
        uint8_t init[6 + 32] = { 0 };
        rs_put_u16_le(init, RS_SPICE_MSG_MAIN_INIT);
        rs_put_u32_le(init + 2, 32u);
        rs_put_u32_le(init + 6, 0x7E57u + (uint32_t)i);
        if (!proven_is_ok(rs_write_all(t, ok, 4, until)) || !proven_is_ok(rs_write_all(t, init, sizeof init, until))) return;
        if (m->big) {
            uint8_t *b = malloc(6 + BIG);
            if (!b) return;
            bool good = proven_is_ok(rs_read_exact(t, b, 6 + BIG, until)) && rs_get_u32_le(b + 2) == BIG;
            if (good) {
                rs_put_u16_le(b, 0x7FF1u);                       /* echoed under another type */
                good = proven_is_ok(rs_write_all(t, b, 6 + BIG, until));
            }
            free(b);
            if (!good) return;
        }
        m->served++;
        (void)proven_transport_close(t);
    }
}

static rs_spice_connect_options_t opts_for(rs_tunnel_t *tun, const char *host, uint16_t port, rs_spice_diag_t *diag) {
    return (rs_spice_connect_options_t){
        .host = { .ptr = (const uint8_t *)host, .size = strlen(host) },
        .port = port,
        .password = PROVEN_LIT("secret"),
        .channel_type = RS_SPICE_CH_MAIN,
        .timeout_ms = 15000,
        .max_msg_bytes = 1u << 20,
        .allow_insecure_plaintext = true,
        .diag = diag,
        .tunnel = tun,
    };
}

typedef struct { proven_tls_config_t *srv; proven_mem_view_t ca; } tls_kit_t;

static int run_session(uint32_t loss, const tls_kit_t *tls) {
    rig_t *r = rig_up(loss);
    TT_ASSERT(r != nullptr);
    mock_t m = { .peer = &r->peer, .conns = 1, .big = true, .tls = tls ? tls->srv : nullptr };
    TT_ASSERT(proven_is_ok(proven_thread_create(&m.th, nullptr, mock_thread, &m)));
    proven_allocator_t a = proven_heap_allocator();
    rs_spice_diag_t diag;
    rs_spice_connect_options_t o = opts_for(r->tun, "10.0.0.1", SPORT, &diag);
    if (tls) {
        o.use_tls = true;
        o.allow_insecure_plaintext = false;
        o.ca_pem = tls->ca;
        o.tls_hostname = PROVEN_LIT("spice.test");
    }
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr;
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_OK && lerr == RS_SPICE_LINK_ERR_OK);
    TT_ASSERT(proven_transport_is_valid(ch.tunnel_conn) && !proven_net_conn_is_open(&ch.tcp));
    TT_ASSERT((tls != nullptr) == (ch.tls_config != nullptr));
    rs_spice_msg_hdr_t h;
    proven_mem_t body;
    TT_ASSERT(rs_spice_channel_read_msg(&ch, a, proven_net_deadline_in(15000), &h, &body) == PROVEN_OK);
    TT_ASSERT(h.type == RS_SPICE_MSG_MAIN_INIT && h.size == 32 && rs_get_u32_le(body.ptr) == 0x7E57u);
    a.free_fn(a.ctx, body.ptr);
    uint8_t *big = malloc(BIG);
    TT_ASSERT(big != nullptr);
    for (size_t i = 0; i < BIG; ++i) big[i] = (uint8_t)(i * 2654435761u >> 13);
    TT_ASSERT(rs_spice_channel_write_msg(&ch, 0x7FF0u, (proven_mem_view_t){ .ptr = big, .size = BIG },
                                         proven_net_deadline_in(30000)) == PROVEN_OK);
    TT_ASSERT(rs_spice_channel_read_msg(&ch, a, proven_net_deadline_in(30000), &h, &body) == PROVEN_OK);
    TT_ASSERT(h.type == 0x7FF1u && h.size == BIG && memcmp(body.ptr, big, BIG) == 0);
    a.free_fn(a.ctx, body.ptr);
    free(big);
    (void)proven_thread_join(&m.th);
    TT_ASSERT(m.served == 1);
    /* the server closed: the next read ends */
    proven_err_t end = rs_spice_channel_read_msg(&ch, a, proven_net_deadline_in(10000), &h, &body);
    TT_ASSERT(end == PROVEN_ERR_EOF || (tls && end == PROVEN_ERR_PROTOCOL));
    rs_utcp_stats_t st;
    rs_tunnel_stats(r->tun, &st);
    if (loss) TT_ASSERT(r->link.dropped > 0);   /* which packets drop depends on thread timing */
    rs_spice_channel_close(&ch);
    TT_ASSERT(!proven_transport_is_valid(ch.tunnel_conn));
    rig_down(r);
    return 0;
}

typedef struct { rs_spice_channel_t *ch; proven_err_t err; uint64_t ms; _Atomic bool started; } blocked_t;
static void blocked_reader(void *ctx) {
    blocked_t *b = ctx;
    rs_spice_msg_hdr_t h;
    proven_mem_t body;
    uint64_t t0 = ms_now();
    atomic_store(&b->started, true);
    b->err = rs_spice_channel_read_msg(b->ch, proven_heap_allocator(), PROVEN_NET_NO_DEADLINE, &h, &body);
    b->ms = ms_now() - t0;
}

static int test_errors_and_shutdown(void) {
    rig_t *r = rig_up(0);
    TT_ASSERT(r != nullptr);
    proven_allocator_t a = proven_heap_allocator();
    rs_spice_diag_t diag;
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr;

    /* nobody listens on that port: refused, at the TCP stage */
    rs_spice_connect_options_t o = opts_for(r->tun, "10.0.0.1", SPORT + 1, &diag);
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_ERR_REFUSED);
    TT_ASSERT(diag.stage == RS_SPICE_STAGE_TCP_CONNECT && !proven_transport_is_valid(ch.tunnel_conn));
    /* a name that nobody looked up; a bad literal is refused before any packet */
    o = opts_for(r->tun, "spice.example", SPORT, &diag);
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED && diag.stage == RS_SPICE_STAGE_DNS_RESOLVE);
    o = opts_for(r->tun, "10.0.0.256", SPORT, &diag);
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_ERR_INVALID_FORMAT);
    uint32_t ip = 0;
    TT_ASSERT(rs_tunnel_parse_ipv4(PROVEN_LIT("192.168.10.200"), &ip) == PROVEN_OK && ip == 0xC0A80AC8u);
    TT_ASSERT(rs_tunnel_parse_ipv4(PROVEN_LIT("01.2.3.4"), &ip) == PROVEN_ERR_INVALID_FORMAT);
    TT_ASSERT(rs_tunnel_parse_ipv4(PROVEN_LIT("1.2.3"), &ip) == PROVEN_ERR_INVALID_FORMAT);
    TT_ASSERT(rs_tunnel_parse_ipv4(PROVEN_LIT("1.2.3.4.5"), &ip) == PROVEN_ERR_INVALID_FORMAT);

    /* a reader blocked without a deadline is woken by shutdown_io from another thread */
    mock_t m = { .peer = &r->peer, .conns = 1 };
    TT_ASSERT(proven_is_ok(proven_thread_create(&m.th, nullptr, mock_thread, &m)));
    o = opts_for(r->tun, "10.0.0.1", SPORT, &diag);
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_OK);
    rs_spice_msg_hdr_t h;
    proven_mem_t body;
    TT_ASSERT(rs_spice_channel_read_msg(&ch, a, proven_net_deadline_in(10000), &h, &body) == PROVEN_OK);
    a.free_fn(a.ctx, body.ptr);
    (void)proven_thread_join(&m.th);
    /* the mock closed its side; open a second channel that stays idle */
    rs_spice_channel_close(&ch);
    m = (mock_t){ .peer = &r->peer, .conns = 1 };
    TT_ASSERT(proven_is_ok(proven_thread_create(&m.th, nullptr, mock_thread, &m)));
    TT_ASSERT(rs_spice_channel_connect(a, &o, &ch, &lerr) == PROVEN_OK);
    TT_ASSERT(rs_spice_channel_read_msg(&ch, a, proven_net_deadline_in(10000), &h, &body) == PROVEN_OK);
    a.free_fn(a.ctx, body.ptr);
    (void)proven_thread_join(&m.th);
    /* poll with a short deadline: AGAIN, not an error */
    proven_err_t pe = rs_spice_channel_poll_msg(&ch, a, 20u, 1000u, &h, &body);
    TT_ASSERT(pe == PROVEN_ERR_AGAIN || pe == PROVEN_ERR_EOF);
    rs_spice_channel_close(&ch);

    /* connections that stay open, and a blocked reader on one of them */
    proven_transport_t keep[RS_UTCP_MAX_CONN];
    int opened = 0;
    for (; opened < RS_UTCP_MAX_CONN; ++opened) {
        if (rs_tunnel_dial(r->tun, SERVER_IP, SPORT, proven_net_deadline_in(5000), &keep[opened]) != PROVEN_OK) break;
    }
    TT_ASSERT(opened >= RS_UTCP_MAX_CONN - 3);           /* closed ones in FIN_WAIT_2 may still linger */
    proven_transport_t extra;
    if (opened == RS_UTCP_MAX_CONN)
        TT_ASSERT(rs_tunnel_dial(r->tun, SERVER_IP, SPORT, proven_net_deadline_in(1000), &extra) == PROVEN_ERR_LIMIT);
    rs_spice_channel_t idle = { 0 };
    idle.transport = keep[0];
    idle.tunnel_conn = keep[0];
    idle.mini_header = true;
    idle.max_msg_bytes = 4096;
    blocked_t b = { .ch = &idle };
    proven_thread_t bt = { 0 };
    TT_ASSERT(proven_is_ok(proven_thread_create(&bt, nullptr, blocked_reader, &b)));
    while (!atomic_load(&b.started)) proven_thread_yield();
    uint64_t t0 = ms_now();
    while (ms_now() - t0 < 50) proven_thread_yield();          /* most likely blocked by now */
    rs_spice_channel_shutdown_io(&idle);
    (void)proven_thread_join(&bt);
    TT_ASSERT(b.err == PROVEN_ERR_EOF && b.ms < 5000);
    TT_ASSERT(rs_tunnel_dial(r->tun, SERVER_IP, SPORT, proven_net_deadline_in(1000), &extra) == PROVEN_ERR_LIMIT ||
              opened < RS_UTCP_MAX_CONN);

    /* stopping the tunnel with transports still open: they fail, and closing them frees all */
    rs_tunnel_t *tun = r->tun;
    rs_tunnel_stop(tun);
    uint8_t x;
    proven_result_size_t rr = proven_transport_read(keep[1], (proven_mem_mut_t){ .ptr = &x, .size = 1 }, proven_net_deadline_in(100));
    TT_ASSERT(rr.err == PROVEN_ERR_RESET);
    TT_ASSERT(rs_tunnel_dial(tun, SERVER_IP, SPORT, proven_net_deadline_in(100), &extra) == PROVEN_ERR_INVALID_STATE);
    for (int i = 0; i < opened; ++i) (void)proven_transport_close(keep[i]);
    r->tun = nullptr;
    rig_down(r);
    return 0;
}

#ifndef _WIN32
#include <unistd.h>

static bool slurp(const char *path, proven_u8str_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    static uint8_t buf[16384];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    proven_result_u8str_t r = proven_u8str_create(proven_heap_allocator(), n + 1u);
    if (!proven_is_ok(r.err)) return false;
    *out = r.value;
    return proven_is_ok(proven_u8str_append(out, (proven_u8str_view_t){ .ptr = buf, .size = n }));
}

/* TLS 1.3 from the client through the tunnel to the mock: a CA and a server certificate made
 * by the openssl tool, as test_p1 does. */
static int run_tls_session(void) {
    char dir[] = "/tmp/rubraspice_tun_XXXXXX";
    TT_ASSERT(mkdtemp(dir) != nullptr);
    char cmd[2048];
    snprintf(cmd, sizeof cmd,
             "cd %s && openssl ecparam -name prime256v1 -genkey -noout -out ca.key 2>/dev/null && "
             "openssl req -x509 -new -key ca.key -subj '/CN=TunCA' -days 1 -out ca.pem 2>/dev/null && "
             "openssl ecparam -name prime256v1 -genkey -noout -out srv.key 2>/dev/null && "
             "openssl req -new -key srv.key -subj '/CN=spice.test' -out srv.csr 2>/dev/null && "
             "printf 'subjectAltName=DNS:spice.test\\nextendedKeyUsage=serverAuth\\n' > ext.cnf && "
             "openssl x509 -req -in srv.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 1 "
             "-extfile ext.cnf -out srv.pem 2>/dev/null",
             dir);
    int rc = system(cmd);
    proven_u8str_t ca = { 0 }, cert = { 0 }, key = { 0 };
    char path[600];
    bool ok = rc == 0;
    snprintf(path, sizeof path, "%s/ca.pem", dir);  ok = ok && slurp(path, &ca);
    snprintf(path, sizeof path, "%s/srv.pem", dir); ok = ok && slurp(path, &cert);
    snprintf(path, sizeof path, "%s/srv.key", dir); ok = ok && slurp(path, &key);
    snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
    TT_ASSERT(ok);
    proven_tls_options_t so = {
        .alloc = proven_heap_allocator(),
        .certificate_pem = proven_mem_view_from_u8(proven_u8str_as_view(&cert)),
        .private_key_pem = proven_mem_view_from_u8(proven_u8str_as_view(&key)),
        .min_version = PROVEN_TLS_VERSION_1_2,
        .max_version = PROVEN_TLS_VERSION_1_3,
    };
    tls_kit_t kit = { .ca = proven_mem_view_from_u8(proven_u8str_as_view(&ca)) };
    TT_ASSERT(proven_is_ok(proven_tls_config_create(&so, &kit.srv)));
    int res = run_session(3, &kit);
    proven_tls_config_destroy(kit.srv);
    proven_u8str_destroy(proven_heap_allocator(), &ca);
    proven_u8str_destroy(proven_heap_allocator(), &cert);
    proven_u8str_destroy(proven_heap_allocator(), &key);
    return res;
}
#endif

/* ---- names: rs_dns messages, and the question carried through the tunnel (R5.5) ---- */

/* Answers to `name` A with id 0x1234: header flags/rcode, then the records given as raw bytes. */
static size_t dns_msg(uint8_t *b, const char *name, uint8_t f2, uint8_t f3, uint8_t records, const uint8_t *rr, size_t rn) {
    size_t n = rs_dns_query(proven_u8str_view_from_cstr(name), 0x1234u, b, 512u);
    b[2] = f2; b[3] = f3; b[7] = records;
    if (rn > 0u) memcpy(b + n, rr, rn);
    return n + rn;
}

static int test_dns_messages(void) {
    static const char *const good[] = { "a", "vm1.lan", "VM-1.home_net.", "10gbe.lan", "1.2.3.x" };
    static const char *const bad[] = { "", ".", "a..b", ".a", "a b", "10.0.0.256", "1.2.3", "vm.1", "h\xc3\xa9.lan", "a/b", "a:1" };
    for (size_t i = 0; i < sizeof good / sizeof good[0]; ++i) TT_ASSERT(rs_dns_name_ok(proven_u8str_view_from_cstr(good[i])));
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) TT_ASSERT(!rs_dns_name_ok(proven_u8str_view_from_cstr(bad[i])));
    char l[300];
    memset(l, 'a', sizeof l);
    TT_ASSERT(rs_dns_name_ok((proven_u8str_view_t){ .ptr = (const uint8_t *)l, .size = 63 }));
    TT_ASSERT(!rs_dns_name_ok((proven_u8str_view_t){ .ptr = (const uint8_t *)l, .size = 64 }));
    for (size_t i = 63; i < sizeof l; i += 64) l[i] = '.';
    TT_ASSERT(rs_dns_name_ok((proven_u8str_view_t){ .ptr = (const uint8_t *)l, .size = 253 }));
    TT_ASSERT(!rs_dns_name_ok((proven_u8str_view_t){ .ptr = (const uint8_t *)l, .size = 254 }));

    /* RFC 1035: the bytes of a question */
    static const uint8_t q[] = { 0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 'v', 'm', '1', 3, 'l', 'a', 'n', 0, 0, 1, 0, 1 };
    uint8_t b[512], junk[512];
    TT_ASSERT(rs_dns_query(PROVEN_LIT("VM1.lan."), 0x1234u, b, sizeof b) == sizeof q && memcmp(b, q, sizeof q) == 0);
    TT_ASSERT(rs_dns_query(PROVEN_LIT("vm1.lan"), 1u, b, sizeof q - 1u) == 0u);

    uint32_t ips[2];
    size_t n = 0;
    const proven_u8str_view_t vm = PROVEN_LIT("vm1.lan");
    /* CNAME vm1.lan -> h.lan (compressed), then two addresses of h.lan and one of another name; room for two.
     * The records start at 25; "h.lan" is spelled out at 59. */
    static const uint8_t rr[] = {
        0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 9, 0, 4, 1, 'H', 0xc0, 16,
        1, 'x', 0xc0, 16, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 6, 6, 6, 6,
        1, 'h', 0xc0, 16, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 10, 0, 0, 7,
        0xc0, 59, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 10, 0, 0, 8,
        0xc0, 59, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 10, 0, 0, 9 };
    size_t len = dns_msg(b, "vm1.lan", 0x81, 0x80, 5, rr, sizeof rr);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_OK && n == 2 && ips[0] == 0x0A000007u && ips[1] == 0x0A000008u);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1235u, ips, 2, &n) == PROVEN_ERR_INVALID_FORMAT);
    TT_ASSERT(rs_dns_answer(b, len, PROVEN_LIT("vm2.lan"), 0x1234u, ips, 2, &n) == PROVEN_ERR_INVALID_FORMAT);
    for (size_t cut = 0; cut < len; ++cut) {                                          /* cut anywhere: refused, from an exact buffer */
        uint8_t *c = malloc(cut + 1u);
        TT_ASSERT(c != nullptr);
        memcpy(c, b, cut);
        proven_err_t e = rs_dns_answer(c, cut, vm, 0x1234u, ips, 2, &n);
        free(c);
        TT_ASSERT(e == PROVEN_ERR_INVALID_FORMAT);
    }
    len = dns_msg(b, "vm1.lan", 0x81, 0x83, 0, nullptr, 0);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_ERR_NOT_FOUND);
    len = dns_msg(b, "vm1.lan", 0x81, 0x80, 0, nullptr, 0);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_ERR_NOT_FOUND);   /* the name has only other records */
    len = dns_msg(b, "vm1.lan", 0x81, 0x85, 0, nullptr, 0);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_ERR_IO);          /* refused */
    static const uint8_t self[] = { 0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 9, 0, 2, 0xc0, 12 };  /* stands for itself */
    len = dns_msg(b, "vm1.lan", 0x81, 0x80, 1, self, sizeof self);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_ERR_NOT_FOUND);
    static const uint8_t loop[] = { 0xc0, 25, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 1, 2, 3, 4 };   /* a pointer to itself */
    len = dns_msg(b, "vm1.lan", 0x81, 0x80, 1, loop, sizeof loop);
    TT_ASSERT(rs_dns_answer(b, len, vm, 0x1234u, ips, 2, &n) == PROVEN_ERR_INVALID_FORMAT);

    uint32_t x = 0x2545F491u;
    len = dns_msg(b, "vm1.lan", 0x81, 0x80, 5, rr, sizeof rr);
    for (int i = 0; i < 200000; ++i) {
        memcpy(junk, b, len);
        for (int k = 0; k < 4; ++k) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; junk[12u + x % (len - 12u)] = (uint8_t)(x >> 24); }
        (void)rs_dns_answer(junk, len, vm, 0x1234u, ips, 2, &n);
        TT_ASSERT(n <= 2);
    }
    return 0;
}

typedef struct { tpeer_t *peer; const uint8_t *how; int conns; proven_thread_t th; } dns_srv_t;

/* One connection per entry of `how`: 0 answers 10.0.0.1, 3 no such name, 9 closes without a word. */
static void dns_thread(void *ctx) {
    dns_srv_t *d = ctx;
    for (int i = 0; i < d->conns; ++i) {
        proven_transport_t t;
        if (!peer_accept(d->peer, 10000, &t)) return;
        proven_net_deadline_t until = proven_net_deadline_in(5000);
        uint8_t b[600];
        if (d->how[i] != 9u && proven_is_ok(rs_read_exact(t, b, 2, until)) && b[0] == 0u &&
            proven_is_ok(rs_read_exact(t, b + 2, b[1], until))) {
            static const uint8_t rr[] = { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 10, 0, 0, 1 };
            size_t n = 2u + b[1];
            b[4] = 0x81; b[5] = (uint8_t)(0x80u | d->how[i]);
            if (d->how[i] == 0u) { b[9] = 1; memcpy(b + n, rr, sizeof rr); n += sizeof rr; }
            b[1] = (uint8_t)(n - 2u);
            (void)rs_write_all(t, b, n, until);
        }
        (void)proven_transport_close(t);
    }
}

static bool dns_never(void *ctx) { (void)ctx; return false; }
static bool dns_at_once(void *ctx) { (void)ctx; return true; }

static int test_dns_in_tunnel(void) {
    rig_t *r = rig_up(0);
    TT_ASSERT(r != nullptr);
    static const uint8_t how[] = { 0, 9, 0, 3 };
    dns_srv_t d = { .peer = &r->peer, .how = how, .conns = 4 };
    TT_ASSERT(proven_is_ok(proven_thread_create(&d.th, nullptr, dns_thread, &d)));
    const uint32_t srv[2] = { SERVER_IP, SERVER_IP };
    const proven_u8str_view_t vm = PROVEN_LIT("vm1.lan");
    uint32_t ips[4];
    size_t n = 0;
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 2, SPORT, vm, dns_never, nullptr, ips, 4, &n) == PROVEN_OK && n == 1 && ips[0] == SERVER_IP);
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 2, SPORT, vm, nullptr, nullptr, ips, 4, &n) == PROVEN_OK && n == 1);   /* the second server */
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 2, SPORT, vm, nullptr, nullptr, ips, 4, &n) == PROVEN_ERR_NOT_FOUND);  /* its word is final */
    TT_ASSERT(proven_is_ok(proven_thread_join(&d.th)));
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 1, SPORT + 1, vm, nullptr, nullptr, ips, 4, &n) == PROVEN_ERR_REFUSED);
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 1, SPORT, vm, dns_at_once, nullptr, ips, 4, &n) == PROVEN_ERR_CANCELLED);
    TT_ASSERT(rs_tunnel_resolve(r->tun, srv, 1, SPORT, PROVEN_LIT("10.0.0.256"), nullptr, nullptr, ips, 4, &n) == PROVEN_ERR_INVALID_ARG);

    /* the channel goes to the address found; `host` stays the name (what TLS checks) */
    mock_t m = { .peer = &r->peer, .conns = 1 };
    TT_ASSERT(proven_is_ok(proven_thread_create(&m.th, nullptr, mock_thread, &m)));
    rs_spice_diag_t diag;
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr;
    rs_spice_connect_options_t o = opts_for(r->tun, "vm1.lan", SPORT, &diag);
    o.tunnel_ip = SERVER_IP;
    TT_ASSERT(rs_spice_channel_connect(proven_heap_allocator(), &o, &ch, &lerr) == PROVEN_OK);
    rs_spice_channel_close(&ch);
    TT_ASSERT(proven_is_ok(proven_thread_join(&m.th)));
    rig_down(r);
    return 0;
}

typedef struct { rs_tunnel_t *tun; bool resolve; atomic_bool started; proven_err_t err; } dial_t;
static void dial_thread(void *ctx) {
    dial_t *d = ctx;
    atomic_store(&d->started, true);
    if (d->resolve) {
        uint32_t server[2] = { SERVER_IP, SERVER_IP + 1u }, ips[2];
        size_t n = 0;
        d->err = rs_tunnel_resolve(d->tun, server, 2, SPORT, PROVEN_LIT("vm1.lan"), nullptr, nullptr, ips, 2, &n);
    } else {
        proven_transport_t t;
        d->err = rs_tunnel_dial(d->tun, SERVER_IP, SPORT, proven_net_deadline_in(20000), &t);
        if (proven_is_ok(d->err)) (void)proven_transport_close(t);
    }
}

/* RFC-0006 M-05: rs_tunnel_stop while another thread waits in a dial that nobody answers. The
 * tunnel's memory must last until that call is back (AddressSanitizer tells). */
static int test_stop_while_dialing(void) {
    for (int k = 0; k < 2; ++k) {
        rig_t *r = rig_up(100);                                  /* every packet is lost */
        TT_ASSERT(r != nullptr);
        dial_t d = { .tun = r->tun, .resolve = k == 1 };
        proven_thread_t th = { 0 };
        TT_ASSERT(proven_is_ok(proven_thread_create(&th, nullptr, dial_thread, &d)));
        while (!atomic_load(&d.started)) proven_thread_yield();
        proven_time_sleep(50u);
        uint64_t t0 = ms_now();
        rs_tunnel_stop(r->tun);
        r->tun = nullptr;
        TT_ASSERT(proven_is_ok(proven_thread_join(&th)));
        TT_ASSERT(d.err == PROVEN_ERR_INVALID_STATE && ms_now() - t0 < 3000);
        rig_down(r);
    }
    return 0;
}

int test_tunnel_run_all(void) {
    if (test_stop_while_dialing()) return 1;
    if (test_dns_messages()) return 1;
    if (test_dns_in_tunnel()) return 1;
    if (run_session(0, nullptr)) return 1;
    if (run_session(5, nullptr)) return 1;
#ifndef _WIN32
    if (run_tls_session()) return 1;
#endif
    if (test_errors_and_shutdown()) return 1;
#ifndef _WIN32
    printf("rubraspice test_tunnel: names (DNS messages, 200000 altered answers, lookup in the tunnel), SPICE over the tunnel (0 %% / 5 %% loss, TLS at 3 %%), errors, shutdown_io, stop passed\n");
#else
    printf("rubraspice test_tunnel: names (DNS messages, 200000 altered answers, lookup in the tunnel), SPICE over the tunnel (0 %% / 5 %% loss; TLS case is POSIX-only), errors, shutdown_io, stop passed\n");
#endif
    return 0;
}
