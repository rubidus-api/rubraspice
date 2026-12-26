/* SPDX-License-Identifier: MIT */
#include "rs_tunnel.h"

#include "rs_dns.h"
#include "rs_spice_conn.h"

#include <stdatomic.h>
#include <string.h>

/* The tunnel thread waits at most this long, so a timer armed by a write (RTO, persist) runs
 * at most this late. Delayed ACKs are armed by input, on the thread itself. */
#define RS_TUNNEL_TICK_MS 10u

typedef struct rs_tunnel_conn rs_tunnel_conn_t;

struct rs_tunnel {
    proven_allocator_t alloc;
    rs_tunnel_link_t link;
    proven_mutex_t mu;
    proven_cond_t cv;            /* broadcast whenever a connection may have changed */
    proven_thread_t thread;
    bool stopping, stopped;
    int refs;                    /* 1 until stopped, plus one per open transport and call that waits */
    rs_utcp_t tcp;
};

struct rs_tunnel_conn {
    rs_tunnel_t *t;
    int id;
    bool shut;
};

static uint64_t now_ms(void) { return (uint64_t)proven_time_monotonic_now() / 1000000u; }

/* Sends what rs_utcp has to send now. Lock held. */
static void pump(rs_tunnel_t *t, uint64_t now) {
    uint8_t pkt[RS_UTCP_MAX_MTU];
    size_t n;
    while ((n = rs_utcp_output(&t->tcp, now, pkt, sizeof pkt)) != 0) (void)t->link.send_fn(t->link.ctx, pkt, n);
}

/* Lock held; frees when the last reference goes. Returns true when it did (unlock is done). */
static bool unref_locked(rs_tunnel_t *t) {
    if (--t->refs > 0) return false;
    proven_mutex_unlock(&t->mu);
    proven_cond_destroy(&t->cv);
    proven_mutex_destroy(&t->mu);
    t->alloc.free_fn(t->alloc.ctx, t);
    return true;
}

static void tunnel_thread(void *ctx) {
    rs_tunnel_t *t = ctx;
    uint8_t pkt[RS_UTCP_MAX_MTU + 64];
    for (;;) {
        proven_mutex_lock(&t->mu);
        bool stop = t->stopping;
        uint64_t now = now_ms();
        uint64_t due = rs_utcp_next_timer(&t->tcp);
        proven_mutex_unlock(&t->mu);
        if (stop) break;
        uint64_t wait = due <= now ? 0u : due - now;
        if (wait > RS_TUNNEL_TICK_MS) wait = RS_TUNNEL_TICK_MS;
        proven_result_size_t r = t->link.recv_fn(t->link.ctx, pkt, sizeof pkt, proven_net_deadline_in((uint32_t)wait));
        proven_mutex_lock(&t->mu);
        now = now_ms();
        if (proven_is_ok(r.err) && r.value > 0) rs_utcp_input(&t->tcp, pkt, r.value, now);
        pump(t, now);
        proven_cond_broadcast(&t->cv);
        proven_mutex_unlock(&t->mu);
    }
}

proven_err_t rs_tunnel_start(proven_allocator_t alloc, uint32_t local_ip, uint16_t mtu, rs_tunnel_link_t link,
                             rs_tunnel_t **out) {
    if (out) *out = nullptr;
    if (!proven_alloc_is_valid(alloc) || !out || !link.send_fn || !link.recv_fn || local_ip == 0)
        return PROVEN_ERR_INVALID_ARG;
    uint64_t seed = 0;
    if (!proven_random_bytes(&seed, sizeof seed)) return PROVEN_ERR_IO;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_tunnel_t), _Alignof(rs_tunnel_t));
    if (!proven_is_ok(m.err)) return m.err;
    rs_tunnel_t *t = (rs_tunnel_t *)(void *)m.value.ptr;
    memset(t, 0, offsetof(rs_tunnel_t, tcp));
    t->alloc = alloc;
    t->link = link;
    t->refs = 1;
    rs_utcp_init(&t->tcp, local_ip, mtu, seed);
    proven_err_t err = proven_mutex_init(&t->mu);
    if (proven_is_ok(err)) {
        err = proven_cond_init(&t->cv);
        if (!proven_is_ok(err)) proven_mutex_destroy(&t->mu);
    }
    if (proven_is_ok(err)) {
        proven_thread_options_t to = { .name = "rs-tunnel" };
        err = proven_thread_create(&t->thread, &to, tunnel_thread, t);
        if (!proven_is_ok(err)) { proven_cond_destroy(&t->cv); proven_mutex_destroy(&t->mu); }
    }
    if (!proven_is_ok(err)) { alloc.free_fn(alloc.ctx, t); return err; }
    *out = t;
    return PROVEN_OK;
}

void rs_tunnel_stop(rs_tunnel_t *t) {
    if (!t) return;
    proven_mutex_lock(&t->mu);
    if (t->stopping) { proven_mutex_unlock(&t->mu); return; }
    t->stopping = true;
    proven_mutex_unlock(&t->mu);
    (void)proven_thread_join(&t->thread);
    proven_mutex_lock(&t->mu);
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i) rs_utcp_abort(&t->tcp, i);
    pump(t, now_ms());                                   /* the RSTs go out while the link lives */
    t->stopped = true;
    proven_cond_broadcast(&t->cv);
    if (!unref_locked(t)) proven_mutex_unlock(&t->mu);
}

void rs_tunnel_stats(rs_tunnel_t *t, rs_utcp_stats_t *out) {
    if (!t || !out) return;
    proven_mutex_lock(&t->mu);
    *out = t->tcp.stats;
    proven_mutex_unlock(&t->mu);
}

static proven_err_t map_err(rs_utcp_err_t e) {
    switch (e) {
    case RS_UTCP_ERR_REFUSED: return PROVEN_ERR_REFUSED;
    case RS_UTCP_ERR_TIMEOUT: return PROVEN_ERR_TIMEOUT;
    case RS_UTCP_ERR_RESET:   return PROVEN_ERR_RESET;
    case RS_UTCP_ERR_ABORTED: return PROVEN_ERR_RESET;
    default:                  return PROVEN_ERR_EOF;
    }
}

/* Waits on the condition until `until`. Lock held. False when the deadline passed. */
static bool wait_until(rs_tunnel_t *t, proven_net_deadline_t until) {
    if (until == PROVEN_NET_NO_DEADLINE) { proven_cond_wait(&t->cv, &t->mu); return true; }
    if (proven_time_monotonic_now() >= until) return false;
    (void)proven_cond_wait_until(&t->cv, &t->mu, until);
    return true;                                         /* the caller checks state, then the clock */
}

static proven_result_size_t conn_read(void *ctx, proven_mem_mut_t dest, proven_net_deadline_t until) {
    rs_tunnel_conn_t *c = ctx;
    rs_tunnel_t *t = c->t;
    if (dest.size == 0 || !dest.ptr) return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    proven_mutex_lock(&t->mu);
    proven_result_size_t r = { .err = PROVEN_ERR_TIMEOUT };
    for (;;) {
        if (c->shut) { r.err = PROVEN_ERR_EOF; break; }
        uint64_t now = now_ms();
        size_t n = rs_utcp_read(&t->tcp, c->id, dest.ptr, dest.size, now);
        if (n) { pump(t, now); r = (proven_result_size_t){ .err = PROVEN_OK, .value = n }; break; }
        rs_utcp_status_t st = rs_utcp_status(&t->tcp, c->id);
        if (st.eof) { r.err = PROVEN_ERR_EOF; break; }
        if (st.phase == RS_UTCP_CLOSED) { r.err = t->stopped ? PROVEN_ERR_RESET : map_err(st.err); break; }
        if (!wait_until(t, until)) break;
    }
    proven_mutex_unlock(&t->mu);
    return r;
}

static proven_result_size_t conn_write(void *ctx, proven_mem_view_t src, proven_net_deadline_t until) {
    rs_tunnel_conn_t *c = ctx;
    rs_tunnel_t *t = c->t;
    if (src.size == 0) return (proven_result_size_t){ .err = PROVEN_OK };
    if (!src.ptr) return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    proven_mutex_lock(&t->mu);
    proven_result_size_t r = { .err = PROVEN_ERR_TIMEOUT };
    for (;;) {
        if (c->shut) { r.err = PROVEN_ERR_RESET; break; }
        rs_utcp_status_t st = rs_utcp_status(&t->tcp, c->id);
        if (st.phase == RS_UTCP_CLOSED) { r.err = t->stopped ? PROVEN_ERR_RESET : map_err(st.err); break; }
        size_t n = rs_utcp_write(&t->tcp, c->id, src.ptr, src.size);
        if (n) { pump(t, now_ms()); r = (proven_result_size_t){ .err = PROVEN_OK, .value = n }; break; }
        if (!wait_until(t, until)) break;
    }
    proven_mutex_unlock(&t->mu);
    return r;
}

static proven_err_t conn_shutdown(void *ctx) {
    rs_tunnel_conn_t *c = ctx;
    proven_mutex_lock(&c->t->mu);
    c->shut = true;
    proven_cond_broadcast(&c->t->cv);
    proven_mutex_unlock(&c->t->mu);
    return PROVEN_OK;
}

static proven_err_t conn_close(void *ctx) {
    rs_tunnel_conn_t *c = ctx;
    rs_tunnel_t *t = c->t;
    proven_mutex_lock(&t->mu);
    if (!t->stopped) {
        uint64_t now = now_ms();
        rs_utcp_close(&t->tcp, c->id, now);
        pump(t, now);
    }
    t->alloc.free_fn(t->alloc.ctx, c);
    if (!unref_locked(t)) proven_mutex_unlock(&t->mu);
    return PROVEN_OK;
}

proven_err_t rs_tunnel_dial(rs_tunnel_t *t, uint32_t ip, uint16_t port, proven_net_deadline_t until,
                            proven_transport_t *out) {
    if (out) *out = (proven_transport_t){ 0 };
    if (!t || !out || ip == 0 || port == 0) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t m = t->alloc.alloc_fn(t->alloc.ctx, sizeof(rs_tunnel_conn_t), _Alignof(rs_tunnel_conn_t));
    if (!proven_is_ok(m.err)) return m.err;
    rs_tunnel_conn_t *c = (rs_tunnel_conn_t *)(void *)m.value.ptr;
    proven_mutex_lock(&t->mu);
    proven_err_t err = PROVEN_OK;
    int id = -1;
    if (t->stopping) err = PROVEN_ERR_INVALID_STATE;
    else if ((id = rs_utcp_connect(&t->tcp, ip, port, now_ms())) < 0) err = PROVEN_ERR_LIMIT;
    t->refs++;                   /* the transport's; also keeps `t` while this waits and another thread stops it */
    if (proven_is_ok(err)) {
        pump(t, now_ms());
        for (;;) {
            rs_utcp_status_t st = rs_utcp_status(&t->tcp, id);
            if (st.phase == RS_UTCP_OPEN) break;
            if (st.phase == RS_UTCP_CLOSED) { err = t->stopped ? PROVEN_ERR_INVALID_STATE : map_err(st.err); break; }
            if (!wait_until(t, until)) { err = PROVEN_ERR_TIMEOUT; break; }
        }
        if (!proven_is_ok(err)) {
            if (!t->stopped) rs_utcp_abort(&t->tcp, id);
        }
    }
    if (!proven_is_ok(err)) {
        t->alloc.free_fn(t->alloc.ctx, c);
        if (!unref_locked(t)) proven_mutex_unlock(&t->mu);
        return err;
    }
    *c = (rs_tunnel_conn_t){ .t = t, .id = id };
    proven_mutex_unlock(&t->mu);
    *out = (proven_transport_t){
        .ctx = c, .read_fn = conn_read, .write_fn = conn_write, .shutdown_fn = conn_shutdown, .close_fn = conn_close,
    };
    return PROVEN_OK;
}

static proven_err_t ask(rs_tunnel_t *t, uint32_t server, uint16_t port, proven_u8str_view_t name,
                        uint32_t *ips, size_t cap, size_t *count) {
    enum { REPLY_MAX = 8192 };
    uint8_t q[2 + RS_DNS_QUERY_CAP], two[2];
    uint16_t id = 0;
    if (!proven_random_bytes(&id, sizeof id)) return PROVEN_ERR_IO;
    size_t n = rs_dns_query(name, id, q + 2, sizeof q - 2);
    if (n == 0) return PROVEN_ERR_INVALID_ARG;
    q[0] = (uint8_t)(n >> 8);
    q[1] = (uint8_t)n;
    proven_net_deadline_t until = proven_net_deadline_in(4000u);
    proven_transport_t tr;
    proven_err_t err = rs_tunnel_dial(t, server, port, until, &tr);
    if (!proven_is_ok(err)) return err;
    proven_result_mem_mut_t m = { 0 };
    err = rs_write_all(tr, q, n + 2, until);
    if (proven_is_ok(err)) err = rs_read_exact(tr, two, 2, until);
    if (proven_is_ok(err)) {
        n = (size_t)two[0] << 8 | two[1];
        if (n > REPLY_MAX) err = PROVEN_ERR_LIMIT;
        else if (n < 12) err = PROVEN_ERR_INVALID_FORMAT;
    }
    if (proven_is_ok(err)) {
        m = t->alloc.alloc_fn(t->alloc.ctx, n, 1);
        err = m.err;
    }
    if (proven_is_ok(err)) {
        err = rs_read_exact(tr, m.value.ptr, n, until);
        if (proven_is_ok(err)) err = rs_dns_answer(m.value.ptr, n, name, id, ips, cap, count);
        t->alloc.free_fn(t->alloc.ctx, m.value.ptr);
    }
    (void)proven_transport_close(tr);
    return err;
}

proven_err_t rs_tunnel_resolve(rs_tunnel_t *t, const uint32_t *servers, size_t server_count, uint16_t port,
                               proven_u8str_view_t name, bool (*cancelled)(void *ctx), void *ctx,
                               uint32_t *ips, size_t cap, size_t *count) {
    if (!t || !servers || server_count == 0 || !ips || cap == 0 || !count || !rs_dns_name_ok(name)) return PROVEN_ERR_INVALID_ARG;
    proven_err_t err = PROVEN_ERR_NOT_FOUND;
    proven_mutex_lock(&t->mu);
    t->refs++;                                           /* `t` lives through all the servers */
    proven_mutex_unlock(&t->mu);
    for (size_t i = 0; i < server_count; ++i) {
        if (cancelled && cancelled(ctx)) { err = PROVEN_ERR_CANCELLED; break; }
        *count = 0;
        err = ask(t, servers[i], port, name, ips, cap, count);
        if (proven_is_ok(err) || err == PROVEN_ERR_NOT_FOUND) break;
    }
    proven_mutex_lock(&t->mu);
    if (!unref_locked(t)) proven_mutex_unlock(&t->mu);
    return err;
}

proven_err_t rs_tunnel_parse_ipv4(proven_u8str_view_t host, uint32_t *out) {
    if (!out || !host.ptr) return PROVEN_ERR_INVALID_ARG;
    uint32_t ip = 0, part = 0;
    int parts = 0, digits = 0;
    for (size_t i = 0; i <= host.size; ++i) {
        char ch = i < host.size ? (char)host.ptr[i] : '.';
        if (ch >= '0' && ch <= '9') {
            if (digits == 3 || (digits >= 1 && part == 0)) return PROVEN_ERR_INVALID_FORMAT;  /* no leading zeros */
            part = part * 10u + (uint32_t)(ch - '0');
            digits++;
            if (part > 255u) return PROVEN_ERR_INVALID_FORMAT;
        } else if (ch == '.') {
            if (digits == 0 || parts == 4) return PROVEN_ERR_INVALID_FORMAT;
            ip = ip << 8 | part;
            parts++; part = 0; digits = 0;
        } else {
            return PROVEN_ERR_UNSUPPORTED;               /* perhaps a name: rs_tunnel_resolve */
        }
    }
    if (parts != 4) return PROVEN_ERR_INVALID_FORMAT;
    *out = ip;
    return PROVEN_OK;
}
