/* SPDX-License-Identifier: MIT */
/* Live WireGuard interop of the shipped code path: rs_wg + rs_wg_link (UDP) + rs_tunnel +
 * rs_utcp, against a real WireGuard peer and the TCP stack behind it (plan wg-tunnel P1, T027).
 *
 *   rubraspice-tests --live-wg <conf> dns <queries> [loss-permille] [seconds]
 *       DNS over TCP to the conf's first DNS server: batches of pipelined queries, each answer
 *       checked; with seconds, batches go on that long (across rekeys), redialling if the
 *       server closes the connection.
 *   rubraspice-tests --live-wg <conf> bulk <a.b.c.d:port> <up-MiB> <down-MiB> [loss-permille] [seconds]
 *       The sink of tests/wg_ref/live_utcp.py bulk: sizes, upload hashed by the sink (SHA-256),
 *       then a patterned download; with seconds, rounds go on that long (across rekeys).
 *   rubraspice-tests --live-wg <conf> idle <a.b.c.d:port> <quiet-seconds> <down-MiB>
 *       The sink waits before it answers (size field with the top bit set): the tunnel idles,
 *       then the far side sends first.
 *   rubraspice-tests --live-wg <conf> spice <seconds> [loss-permille]
 *       The live SPICE soak (secrets/spice-test.env) with every channel through the tunnel.
 *
 * Prints counts, times and rates only: never a key, an endpoint or an address. */
#include "test_wg_live.h"
#include "test_p3.h"

#include "proven_crypto.h"
#include "rs_tunnel.h"
#include "rs_wg_conf.h"
#include "rs_wg_link.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t ms_now(void) {
    return (int64_t)proven_time_monotonic_now() / 1000000;
}

static void log_line(void *ctx, const char *level, const char *msg) {
    (void)ctx;
    printf("  %s %s\n", level, msg);
    fflush(stdout);
}

static bool read_conf(const char *path, rs_wg_conf_t *c) {
    static uint8_t text[16384];
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "live-wg: cannot open the conf\n");
        return false;
    }
    size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    rs_wg_conf_diag_t d;
    proven_err_t e = n == sizeof text ? PROVEN_ERR_LIMIT
                                      : rs_wg_conf_parse((proven_u8str_view_t){ .ptr = text, .size = n }, c, &d);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof text });
    if (!proven_is_ok(e)) {
        fprintf(stderr, "live-wg: conf line %zu key %s: %s\n", d.line, d.key, proven_err_name(e));
        return false;
    }
    return true;
}

typedef struct {
    rs_wg_link_t *link;
    rs_tunnel_t *tun;
} rig_t;

static void rig_close(rig_t *r) {
    if (r->tun) rs_tunnel_stop(r->tun);
    if (r->link) rs_wg_link_close(r->link);
    r->tun = nullptr;
    r->link = nullptr;
}

static void print_stats(rig_t *r) {
    rs_wg_link_stats_t s;
    rs_wg_link_stats(r->link, &s);
    rs_utcp_stats_t u;
    rs_tunnel_stats(r->tun, &u);
    uint64_t drops = 0;
    for (int i = 0; i < RS_WG_DROP__COUNT; ++i) drops += s.wg.drops[i];
    printf("wg: handshakes %" PRIu64 " initiations %" PRIu64 " keepalives out %" PRIu64 " in %" PRIu64
           " packets out %" PRIu64 " in %" PRIu64 " drops %" PRIu64 " (auth %" PRIu64 " replay %" PRIu64
           ") foreign %" PRIu64 " not-allowed %" PRIu64 " udp-errors %" PRIu64 " test-lost %" PRIu64 "\n",
           s.wg.handshakes, s.wg.initiations, s.wg.keepalives_sent, s.wg.keepalives_received, s.wg.tx_packets,
           s.wg.rx_packets, drops, s.wg.drops[RS_WG_DROP_AUTH], s.wg.drops[RS_WG_DROP_REPLAY], s.foreign,
           s.not_allowed, s.udp_errors, s.lost);
    printf("tcp: retransmits %" PRIu64 " fast %" PRIu64 " timeouts %" PRIu64 " out-of-window %" PRIu64 "\n",
           u.retransmits, u.fast_retransmits, u.timeouts, u.drop_out_of_window);
}

static int rig_open(rig_t *r, const rs_wg_conf_t *c, uint32_t loss) {
    proven_net_addr_t ep[4];
    size_t n = 0;
    if (!proven_is_ok(proven_net_resolve(proven_u8str_view_from_cstr(c->endpoint_host), c->endpoint_port, ep, 4, &n))) {
        fprintf(stderr, "live-wg: endpoint not resolved\n");
        return 1;
    }
    size_t i = 0;
    while (i < n && ep[i].family != PROVEN_NET_FAMILY_IPV4) ++i;
    if (i == n) {
        fprintf(stderr, "live-wg: endpoint has no IPv4 address\n");
        return 1;
    }
    rs_wg_link_options_t o = { .conf = c, .endpoint = ep[i], .log = log_line, .loss_permille = loss };
    if (!proven_is_ok(rs_wg_link_open(proven_heap_allocator(), &o, &r->link))) {
        fprintf(stderr, "live-wg: link open failed\n");
        return 1;
    }
    int64_t t0 = ms_now();
    proven_err_t e = rs_wg_link_handshake(r->link, proven_net_deadline_in(15000), nullptr, nullptr);
    if (!proven_is_ok(e)) {
        fprintf(stderr, "live-wg: handshake: %s\n", proven_err_name(e));
        rig_close(r);
        return 1;
    }
    printf("handshake: ok in %" PRId64 " ms\n", ms_now() - t0);
    if (!proven_is_ok(rs_tunnel_start(proven_heap_allocator(), c->address.ip, c->mtu, rs_wg_link_as_tunnel(r->link), &r->tun))) {
        fprintf(stderr, "live-wg: tunnel start failed\n");
        rig_close(r);
        return 1;
    }
    return 0;
}

static bool read_exact(proven_transport_t t, uint8_t *p, size_t n, proven_net_deadline_t until) {
    size_t got = 0;
    while (got < n) {
        proven_result_size_t r = proven_transport_read(t, (proven_mem_mut_t){ .ptr = p + got, .size = n - got }, until);
        if (!proven_is_ok(r.err)) return false;
        got += r.value;
    }
    return true;
}

/* One batch: `q` pipelined queries for example.com A, answers matched by id. */
static int dns_batch(proven_transport_t t, uint32_t q, uint32_t batch) {
    static const uint8_t query[] = { 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
                                     3, 'c', 'o', 'm', 0, 0, 1, 0, 1 };
    size_t one = 2 + 2 + sizeof query;
    uint8_t *msg = malloc(one * q);
    if (!msg) return -1;
    for (uint32_t i = 0; i < q; ++i) {
        uint8_t *p = msg + one * i;
        uint16_t id = (uint16_t)(batch * 4099u + i);
        p[0] = 0;
        p[1] = (uint8_t)(2 + sizeof query);
        p[2] = (uint8_t)(id >> 8);
        p[3] = (uint8_t)id;
        memcpy(p + 4, query, sizeof query);
    }
    proven_result_size_t w = proven_transport_write_all(t, (proven_mem_view_t){ .ptr = msg, .size = one * q },
                                                        proven_net_deadline_in(30000));
    free(msg);
    if (!proven_is_ok(w.err)) return -1;
    uint8_t ans[1024];
    static uint8_t seen[65536];                    /* answers may come in any order (RFC 7766) */
    memset(seen, 0, sizeof seen);
    for (uint32_t i = 0; i < q; ++i) {
        uint8_t lb[2];
        if (!read_exact(t, lb, 2, proven_net_deadline_in(30000))) return (int)i;
        size_t n = (size_t)lb[0] << 8 | lb[1];
        if (n < 12 || n > sizeof ans || !read_exact(t, ans, n, proven_net_deadline_in(30000))) return (int)i;
        uint16_t id = (uint16_t)(ans[0] << 8 | ans[1]);
        uint16_t k = (uint16_t)(id - (uint16_t)(batch * 4099u));
        if (k >= q || seen[k] || !(ans[2] & 0x80)) {
            fprintf(stderr, "live-wg: answer %u of batch %u matches no open query\n", i, batch);
            return -2;
        }
        seen[k] = 1;
    }
    return (int)q;
}

static int run_dns(rig_t *r, const rs_wg_conf_t *c, uint32_t q, uint32_t secs) {
    if (c->dns_count == 0) {
        fprintf(stderr, "live-wg: the conf has no DNS server\n");
        return 1;
    }
    int64_t t0 = ms_now(), end = t0 + (int64_t)secs * 1000;
    uint64_t answers = 0;
    uint32_t batches = 0, dials = 0;
    int64_t worst = 0, last_report = t0;
    proven_transport_t t = { 0 };
    bool open = false;
    for (;;) {
        if (!open) {
            proven_err_t e = rs_tunnel_dial(r->tun, c->dns[0], 53, proven_net_deadline_in(10000), &t);
            if (!proven_is_ok(e)) {
                fprintf(stderr, "live-wg: dial: %s\n", proven_err_name(e));
                return 1;
            }
            open = true;
            dials++;
        }
        int64_t b0 = ms_now();
        int got = dns_batch(t, q, batches);
        int64_t took = ms_now() - b0;
        if (got == -2) {
            (void)proven_transport_close(t);
            return 1;
        }
        if (got >= 0) answers += (uint64_t)got;
        if (got != (int)q) {                       /* the server closed the connection: redial */
            (void)proven_transport_close(t);
            open = false;
            if (dials > 50 || (got <= 0 && dials > 3 && answers == 0)) {
                fprintf(stderr, "live-wg: DNS over TCP keeps failing\n");
                return 1;
            }
            continue;
        }
        if (took > worst) worst = took;
        batches++;
        int64_t now = ms_now();
        if (secs && now - last_report >= 30000) {
            last_report = now;
            printf("  %" PRId64 " s: %" PRIu64 " answers, %u batches, %u dials, slowest batch %" PRId64 " ms\n",
                   (now - t0) / 1000, answers, batches, dials, worst);
            fflush(stdout);
        }
        if (now >= end) break;
        proven_time_sleep(200);
    }
    if (open) (void)proven_transport_close(t);
    printf("dns: %" PRIu64 " answers in %u batches of %u, %u dials, %" PRId64 " ms, slowest batch %" PRId64 " ms\n",
           answers, batches, q, dials, ms_now() - t0, worst);
    return 0;
}

static bool parse_target(const char *target, uint32_t *ip, uint16_t *port) {
    char host[64];
    const char *colon = strrchr(target, ':');
    if (!colon || (size_t)(colon - target) >= sizeof host) return false;
    memcpy(host, target, (size_t)(colon - target));
    host[colon - target] = 0;
    *port = (uint16_t)atoi(colon + 1);
    return proven_is_ok(rs_tunnel_parse_ipv4(proven_u8str_view_from_cstr(host), ip)) && *port != 0;
}

/* One round with the sink. delay_s > 0: no upload; the sink waits that long before answering
 * (idle tunnel, then the far side speaks first). Times in ms into *t_up_ms / *t_down_ms. */
static bool bulk_round(rig_t *r, uint32_t ip, uint16_t port, uint64_t up, uint64_t down, uint32_t delay_s,
                       int64_t *t_up_ms, int64_t *t_down_ms) {
    static uint8_t block[65536];
    for (size_t i = 0; i < sizeof block; ++i) block[i] = (uint8_t)(i * 7u + 3u);
    proven_transport_t t;
    proven_err_t e = rs_tunnel_dial(r->tun, ip, port, proven_net_deadline_in(10000), &t);
    if (!proven_is_ok(e)) {
        fprintf(stderr, "live-wg: dial: %s\n", proven_err_name(e));
        return false;
    }
    int64_t t_conn = ms_now();
    uint64_t up_field = delay_s ? ((uint64_t)1 << 63) | delay_s : up;
    if (delay_s) up = 0;
    uint8_t head[16];
    for (int i = 0; i < 8; ++i) {
        head[i] = (uint8_t)(up_field >> (56 - 8 * i));
        head[8 + i] = (uint8_t)(down >> (56 - 8 * i));
    }
    proven_net_deadline_t until = proven_net_deadline_in(900000);
    bool ok = proven_is_ok(proven_transport_write_all(t, (proven_mem_view_t){ .ptr = head, .size = 16 }, until).err);
    proven_sha256_t h;
    proven_sha256_init(&h);
    for (uint64_t sent = 0; ok && sent < up;) {
        size_t k = up - sent < sizeof block ? (size_t)(up - sent) : sizeof block;
        ok = proven_is_ok(proven_transport_write_all(t, (proven_mem_view_t){ .ptr = block, .size = k }, until).err);
        proven_sha256_update(&h, (proven_mem_view_t){ .ptr = block, .size = k });
        sent += k;
    }
    uint8_t want[32], got[32];
    proven_sha256_final(&h, want);
    ok = ok && read_exact(t, got, 32, until);
    int64_t t_up = ms_now();
    bool up_ok = ok && memcmp(want, got, 32) == 0;
    bool down_ok = ok;
    static uint8_t buf[65536];
    uint64_t recvd = 0;
    while (ok && recvd < down) {
        proven_result_size_t rr = proven_transport_read(t, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }, until);
        if (!proven_is_ok(rr.err)) {
            ok = false;
            break;
        }
        for (size_t i = 0; i < rr.value; ++i)
            if (buf[i] != block[(recvd + i) % sizeof block]) down_ok = false;
        recvd += rr.value;
    }
    (void)proven_transport_close(t);
    *t_up_ms = t_up - t_conn;
    *t_down_ms = ms_now() - t_up;
    if (!up_ok) fprintf(stderr, "live-wg: upload digest %s\n", ok ? "MISMATCH" : "missing");
    if (!down_ok || recvd != down) fprintf(stderr, "live-wg: download %s (%" PRIu64 " of %" PRIu64 ")\n",
                                          down_ok ? "short" : "BAD", recvd, down);
    return up_ok && down_ok && recvd == down;
}

static int run_bulk(rig_t *r, const char *target, double up_mb, double down_mb, uint32_t secs) {
    uint32_t ip = 0;
    uint16_t port = 0;
    if (!parse_target(target, &ip, &port)) return 2;
    uint64_t up = (uint64_t)(up_mb * 1048576.0), down = (uint64_t)(down_mb * 1048576.0);
    int64_t t0 = ms_now(), end = t0 + (int64_t)secs * 1000, worst = 0, last_report = t0;
    uint32_t rounds = 0;
    for (;;) {
        int64_t tu = 0, td = 0;
        if (!bulk_round(r, ip, port, up, down, 0, &tu, &td)) {
            fprintf(stderr, "live-wg: round %u failed after %" PRId64 " s\n", rounds, (ms_now() - t0) / 1000);
            return 1;
        }
        rounds++;
        if (tu + td > worst) worst = tu + td;
        if (rounds == 1)
            printf("bulk: up %.0f MiB sha256 ok in %.1f s (~%.0f Mbit/s); down %.0f MiB ok in %.1f s (~%.0f Mbit/s)\n",
                   up_mb, (double)tu / 1000.0, up_mb * 8388.608 / (double)(tu > 0 ? tu : 1), down_mb, (double)td / 1000.0,
                   down_mb * 8388.608 / (double)(td > 0 ? td : 1));
        int64_t now = ms_now();
        if (secs && now - last_report >= 30000) {
            last_report = now;
            printf("  %" PRId64 " s: %u rounds ok, slowest %" PRId64 " ms\n", (now - t0) / 1000, rounds, worst);
            fflush(stdout);
        }
        if (now >= end) break;
    }
    if (secs) printf("bulk: %u rounds of %.0f+%.0f MiB in %" PRId64 " s, all verified, slowest %" PRId64 " ms\n", rounds, up_mb,
                     down_mb, (ms_now() - t0) / 1000, worst);
    return 0;
}

/* The tunnel idles delay_s seconds (no keepalive from the TCP side), then the far side sends. */
static int run_idle(rig_t *r, const char *target, uint32_t delay_s, double down_mb) {
    uint32_t ip = 0;
    uint16_t port = 0;
    if (!parse_target(target, &ip, &port) || delay_s == 0) return 2;
    int64_t tu = 0, td = 0;
    bool ok = bulk_round(r, ip, port, 0, (uint64_t)(down_mb * 1048576.0), delay_s, &tu, &td);
    int64_t late = tu - (int64_t)delay_s * 1000;
    printf("idle: %u s quiet, first bytes %" PRId64 " ms after the sink spoke, %.0f MiB down in %.1f s %s\n", delay_s, late,
           down_mb, (double)td / 1000.0, ok ? "ok" : "FAILED");
    return ok && late < 10000 ? 0 : 1;
}

int test_wg_run_live(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: --live-wg <conf> dns <queries> [loss-permille] [seconds]\n"
                        "       --live-wg <conf> bulk <a.b.c.d:port> <up-MiB> <down-MiB> [loss-permille] [seconds]\n"
                        "       --live-wg <conf> idle <a.b.c.d:port> <quiet-seconds> <down-MiB>\n"
                        "       --live-wg <conf> spice <seconds> [loss-permille]   (server from secrets/spice-test.env)\n");
        return 2;
    }
    static rs_wg_conf_t c;
    if (!read_conf(argv[2], &c)) return 1;
    bool dns = strcmp(argv[3], "dns") == 0;
    uint32_t loss = 0;
    if (dns && argc > 5) loss = (uint32_t)atoi(argv[5]);
    if (strcmp(argv[3], "bulk") == 0 && argc > 7) loss = (uint32_t)atoi(argv[7]);
    if (strcmp(argv[3], "spice") == 0 && argc > 5) loss = (uint32_t)atoi(argv[5]);
    rig_t r = { 0 };
    if (rig_open(&r, &c, loss)) {
        rs_wg_conf_wipe(&c);
        return 1;
    }
    int rc;
    if (dns)
        rc = run_dns(&r, &c, argc > 4 ? (uint32_t)atoi(argv[4]) : 40u, argc > 6 ? (uint32_t)atoi(argv[6]) : 0u);
    else if (strcmp(argv[3], "bulk") == 0 && argc > 6)
        rc = run_bulk(&r, argv[4], atof(argv[5]), atof(argv[6]), argc > 8 ? (uint32_t)atoi(argv[8]) : 0u);
    else if (strcmp(argv[3], "spice") == 0) {
        /* The live soak of test_p3 (Main, Display, Cursor, Inputs; then a reconnect), every
         * channel through the tunnel. Its host must be an IPv4 literal inside AllowedIPs. */
        test_p3_live_set_tunnel(r.tun);
        rc = test_p3_run_live_soak(argc > 4 ? (uint32_t)atoi(argv[4]) : 30u);
        test_p3_live_set_tunnel(nullptr);
    } else if (strcmp(argv[3], "idle") == 0 && argc > 6)
        rc = run_idle(&r, argv[4], (uint32_t)atoi(argv[5]), atof(argv[6]));
    else
        rc = 2;
    print_stats(&r);
    rig_close(&r);
    rs_wg_conf_wipe(&c);
    printf("live-wg: %s\n", rc == 0 ? "PASS" : "FAIL");
    return rc;
}
