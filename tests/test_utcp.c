/* SPDX-License-Identifier: MIT */
/* rs_utcp: the minimal TCP/IPv4 client of the WireGuard tunnel (plan wg-tunnel, D11).
 * The peer here is a scripted model with its own packet builder and checksum (not rs_utcp's);
 * real-stack interop is tests/wg_ref/live_utcp.py. */
#include "test_utcp.h"

#include "rs_utcp.h"
#include "test_tcp_pkt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "test_utcp: assertion failed at %s:%d: %s\n",          \
                    __FILE__, __LINE__, #expr);                                    \
            return 1;                                                              \
        }                                                                          \
    } while (0)

#define LOCAL 0x0A000002u
#define PEER 0x0A000001u
#define PISS 0x7FFFFF00u
enum { PPORT = 5900, MTU = 1420 };

/* ---- harness ---- */

typedef struct {
    rs_utcp_t *s;
    int id;
    uint16_t lport;
    uint32_t iss;
    uint8_t out[2048];
    size_t out_n;
    pkt_t last;
} env_t;

static bool next_out(env_t *e, uint64_t now) {
    e->out_n = rs_utcp_output(e->s, now, e->out, sizeof e->out);
    if (e->out_n) e->last = parse(e->out, e->out_n);
    return e->out_n != 0;
}

static void feed(env_t *e, uint8_t flags, uint32_t seq, uint32_t ack, uint16_t win, const void *d, size_t n,
                 uint64_t now) {
    uint8_t b[2048];
    size_t len = mk(b, PEER, LOCAL, PPORT, e->lport, flags, seq, ack, win, d, n, false);
    rs_utcp_input(e->s, b, len, now);
}

static rs_utcp_t *new_stack(void) {
    rs_utcp_t *s = calloc(1, sizeof *s);
    if (s) rs_utcp_init(s, LOCAL, MTU, 0x1234567890ABCDEFull);
    return s;
}

/* SYN at t=0, SYN-ACK (MSS 1460, wscale 7, window 512 << 7) at t=10, our ACK. */
static int establish(env_t *e) {
    e->s = new_stack();
    ASSERT_TRUE(e->s != nullptr);
    e->id = rs_utcp_connect(e->s, PEER, PPORT, 0);
    ASSERT_TRUE(e->id >= 0);
    ASSERT_TRUE(next_out(e, 0));
    e->lport = e->last.sport;
    e->iss = e->last.seq;
    uint8_t b[128];
    size_t n = mk(b, PEER, LOCAL, PPORT, e->lport, SYN | ACK, PISS, e->iss + 1, 65535, nullptr, 0, 2);   /* SACK on */
    rs_utcp_input(e->s, b, n, 10);
    ASSERT_TRUE(rs_utcp_status(e->s, e->id).phase == RS_UTCP_OPEN);
    ASSERT_TRUE(next_out(e, 10));
    ASSERT_TRUE(e->last.flags == ACK && e->last.ack == PISS + 1 && e->last.seq == e->iss + 1);
    ASSERT_TRUE(!next_out(e, 10));
    return 0;
}

static int test_syn_format(void) {
    env_t e = { 0 };
    e.s = new_stack();
    ASSERT_TRUE(e.s != nullptr);
    e.id = rs_utcp_connect(e.s, PEER, PPORT, 0);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_CONNECTING);
    ASSERT_TRUE(rs_utcp_next_timer(e.s) == 0);
    ASSERT_TRUE(next_out(&e, 0));
    pkt_t k = e.last;
    ASSERT_TRUE(k.ip_ok && k.tcp_ok && k.df);
    ASSERT_TRUE(k.src == LOCAL && k.dst == PEER && k.dport == PPORT && k.sport >= 49152);
    ASSERT_TRUE(k.flags == SYN && k.mss == MTU - 40 && k.ws == RS_UTCP_RCV_WS && k.sack_ok && k.len == 0);
    ASSERT_TRUE(!next_out(&e, 0));
    /* SYN retransmissions back off 1, 2, 4 ... s; then the connection times out */
    uint64_t t = 0, gap = 1000;
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(rs_utcp_next_timer(e.s) == t + gap);
        ASSERT_TRUE(!next_out(&e, t + gap - 1));
        ASSERT_TRUE(next_out(&e, t + gap) && e.last.flags == SYN && e.last.seq == k.seq);
        t += gap; gap *= 2;
    }
    ASSERT_TRUE(!next_out(&e, t + gap));
    rs_utcp_status_t st = rs_utcp_status(e.s, e.id);
    ASSERT_TRUE(st.phase == RS_UTCP_CLOSED && st.err == RS_UTCP_ERR_TIMEOUT);
    rs_utcp_close(e.s, e.id, t + gap);
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_FREE);
    free(e.s);
    return 0;
}

static int test_refused_and_bad_ack(void) {
    env_t e = { 0 };
    e.s = new_stack();
    e.id = rs_utcp_connect(e.s, PEER, PPORT, 0);
    ASSERT_TRUE(next_out(&e, 0));
    e.lport = e.last.sport; e.iss = e.last.seq;
    feed(&e, RST | ACK, 0, e.iss + 7, 0, nullptr, 0, 5);          /* wrong ack: ignored */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_CONNECTING);
    feed(&e, SYN | ACK, PISS, e.iss + 2, 512, nullptr, 0, 5);     /* SYN-ACK with a wrong ack */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_CONNECTING);
    feed(&e, RST | ACK, 0, e.iss + 1, 0, nullptr, 0, 6);
    rs_utcp_status_t st = rs_utcp_status(e.s, e.id);
    ASSERT_TRUE(st.phase == RS_UTCP_CLOSED && st.err == RS_UTCP_ERR_REFUSED);
    free(e.s);
    return 0;
}

static int test_send_and_receive(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint8_t data[3000];
    for (size_t i = 0; i < sizeof data; ++i) data[i] = (uint8_t)(i * 7u + 3u);
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, data, sizeof data) == sizeof data);
    size_t got = 0;
    uint32_t want_seq = e.iss + 1;
    while (next_out(&e, 20)) {
        ASSERT_TRUE(e.last.tcp_ok && (e.last.flags & ACK) && e.last.seq == want_seq);
        ASSERT_TRUE(e.last.len <= MTU - 40u && memcmp(e.last.data, data + got, e.last.len) == 0);
        got += e.last.len; want_seq += (uint32_t)e.last.len;
    }
    ASSERT_TRUE(got == sizeof data);
    ASSERT_TRUE(rs_utcp_next_timer(e.s) > 20 && rs_utcp_next_timer(e.s) != UINT64_MAX);   /* RTO armed */
    feed(&e, ACK, PISS + 1, want_seq, 512, nullptr, 0, 30);
    ASSERT_TRUE(rs_utcp_next_timer(e.s) == UINT64_MAX);                                    /* all acked */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).writable == RS_UTCP_SND_CAP);

    /* receive: one segment waits for the delayed ACK, the second is acknowledged at once */
    const char *a = "hello", *b = " world";
    feed(&e, ACK | PSH, PISS + 1, want_seq, 512, a, 5, 40);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 5);
    ASSERT_TRUE(!next_out(&e, 40));
    ASSERT_TRUE(rs_utcp_next_timer(e.s) == 80);
    ASSERT_TRUE(next_out(&e, 80) && e.last.ack == PISS + 6 && e.last.len == 0);
    feed(&e, ACK | PSH, PISS + 6, want_seq, 512, b, 6, 90);
    feed(&e, ACK | PSH, PISS + 12, want_seq, 512, "!", 1, 90);
    ASSERT_TRUE(next_out(&e, 90) && e.last.ack == PISS + 13);
    char buf[32] = { 0 };
    ASSERT_TRUE(rs_utcp_read(e.s, e.id, buf, sizeof buf, 90) == 12);
    ASSERT_TRUE(strcmp(buf, "hello world!") == 0);
    /* a stale duplicate is acknowledged again and not delivered twice */
    feed(&e, ACK | PSH, PISS + 1, want_seq, 512, a, 5, 95);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 0);
    ASSERT_TRUE(next_out(&e, 95) && e.last.ack == PISS + 13);
    free(e.s);
    return 0;
}

static int test_out_of_order(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint32_t s0 = PISS + 1, una = e.iss + 1;
    char blk[4][100];
    for (int i = 0; i < 4; ++i) memset(blk[i], 'a' + i, 100);
    feed(&e, ACK, s0 + 300, una, 512, blk[3], 100, 20);          /* D */
    ASSERT_TRUE(next_out(&e, 20) && e.last.ack == s0);             /* duplicate ACK */
    feed(&e, ACK, s0 + 100, una, 512, blk[1], 100, 21);          /* B */
    ASSERT_TRUE(next_out(&e, 21) && e.last.ack == s0);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 0);
    feed(&e, ACK, s0 + 150, una, 512, blk[1], 100, 21);          /* overlaps B and C */
    feed(&e, ACK, s0, una, 512, blk[0], 100, 22);                /* A fills the gap: A B C(half) */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 250);
    ASSERT_TRUE(next_out(&e, 22) && e.last.ack == s0 + 250);
    feed(&e, ACK, s0 + 200, una, 512, blk[2], 100, 23);          /* C: A..D now */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 400);
    char out[400];
    ASSERT_TRUE(rs_utcp_read(e.s, e.id, out, sizeof out, 23) == 400);
    for (int i = 0; i < 400; ++i) {
        char want = i < 100 ? 'a' : i < 250 ? 'b' : i < 300 ? 'c' : 'd';   /* the overlap carried 'b' */
        ASSERT_TRUE(out[i] == want);
    }
    free(e.s);
    return 0;
}

/* RFC 2018: with SACK-permitted from the peer, duplicate ACKs carry the out-of-order blocks,
 * the latest first; without it they carry none. */
static int test_sack(void) {
    for (int permitted = 0; permitted < 2; ++permitted) {
        env_t e = { 0 };
        e.s = new_stack();
        ASSERT_TRUE(e.s != nullptr);
        e.id = rs_utcp_connect(e.s, PEER, PPORT, 0);
        ASSERT_TRUE(next_out(&e, 0));
        e.lport = e.last.sport; e.iss = e.last.seq;
        uint8_t b[128];
        size_t n = mk(b, PEER, LOCAL, PPORT, e.lport, SYN | ACK, PISS, e.iss + 1, 512, nullptr, 0, permitted ? 2 : 1);
        rs_utcp_input(e.s, b, n, 10);
        ASSERT_TRUE(next_out(&e, 10) && e.last.nsack == 0);
        uint32_t s0 = PISS + 1, una = e.iss + 1;
        char d[100];
        memset(d, 'x', sizeof d);
        feed(&e, ACK, s0 + 300, una, 512, d, 100, 20);            /* [300,400) */
        ASSERT_TRUE(next_out(&e, 20) && e.last.ack == s0);
        if (!permitted) { ASSERT_TRUE(e.last.nsack == 0); free(e.s); continue; }
        ASSERT_TRUE(e.last.nsack == 1 && e.last.sack_s[0] == s0 + 300 && e.last.sack_e[0] == s0 + 400);
        feed(&e, ACK, s0 + 100, una, 512, d, 100, 21);            /* [100,200): latest first */
        ASSERT_TRUE(next_out(&e, 21) && e.last.nsack == 2);
        ASSERT_TRUE(e.last.sack_s[0] == s0 + 100 && e.last.sack_e[0] == s0 + 200);
        ASSERT_TRUE(e.last.sack_s[1] == s0 + 300 && e.last.sack_e[1] == s0 + 400);
        ASSERT_TRUE(e.last.ip_ok && e.last.tcp_ok && e.out_n == 40u + 4u + 16u);
        for (int i = 0; i < 6; ++i) feed(&e, ACK, s0 + 600 + 200 * (uint32_t)i, una, 512, d, 100, 22);
        ASSERT_TRUE(next_out(&e, 22) && e.last.nsack == 4);       /* at most four blocks */
        ASSERT_TRUE(e.last.sack_s[0] == s0 + 1600);
        feed(&e, ACK, s0 + 200, una, 512, d, 100, 23);            /* [200,300) joins [100,400) */
        feed(&e, ACK, s0, una, 512, d, 100, 23);                  /* fills the front */
        ASSERT_TRUE(next_out(&e, 23) && e.last.ack == s0 + 400 && e.last.nsack == 4);
        ASSERT_TRUE(e.last.sack_s[1] == s0 + 600 || e.last.sack_s[0] == s0 + 600);
        /* data we send while a gap is open still fits the MTU */
        static uint8_t big[4000];
        ASSERT_TRUE(rs_utcp_write(e.s, e.id, big, sizeof big) == sizeof big);
        while (next_out(&e, 24)) ASSERT_TRUE(e.out_n <= MTU && e.last.tcp_ok);
        free(e.s);
    }
    return 0;
}

static int test_retransmit_and_timeout(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "x", 1) == 1);
    ASSERT_TRUE(next_out(&e, 20) && e.last.len == 1);
    uint32_t seq = e.last.seq;
    uint64_t t = 20;
    uint64_t rto = rs_utcp_next_timer(e.s) - t;
    ASSERT_TRUE(rto >= 200 && rto <= 1000);                       /* RTT 10 ms: the 200 ms floor */
    for (int i = 0; i < 15; ++i) {
        uint64_t at = rs_utcp_next_timer(e.s);
        ASSERT_TRUE(at > t);
        ASSERT_TRUE(next_out(&e, at) && e.last.seq == seq && e.last.len == 1);
        t = at;
    }
    ASSERT_TRUE(!next_out(&e, rs_utcp_next_timer(e.s)));
    rs_utcp_status_t st = rs_utcp_status(e.s, e.id);
    ASSERT_TRUE(st.phase == RS_UTCP_CLOSED && st.err == RS_UTCP_ERR_TIMEOUT);
    ASSERT_TRUE(e.s->stats.timeouts == 1 && e.s->stats.retransmits == 15);
    free(e.s);
    return 0;
}

static int test_fast_retransmit(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    static uint8_t d[5 * 1380];
    memset(d, 0x5A, sizeof d);
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, d, sizeof d) == sizeof d);
    int segs = 0;
    while (next_out(&e, 20)) segs++;
    ASSERT_TRUE(segs == 5);
    uint32_t una = e.iss + 1;
    feed(&e, ACK, PISS + 1, una + 1380, 512, nullptr, 0, 30);  /* first segment acked */
    for (int i = 0; i < 3; ++i) feed(&e, ACK, PISS + 1, una + 1380, 512, nullptr, 0, 31);
    ASSERT_TRUE(next_out(&e, 31) && e.last.seq == una + 1380 && e.last.len == 1380);
    ASSERT_TRUE(e.s->stats.fast_retransmits == 1);
    feed(&e, ACK, PISS + 1, una + 3 * 1380, 512, nullptr, 0, 40); /* partial ACK: the next hole */
    ASSERT_TRUE(next_out(&e, 40) && e.last.seq == una + 3 * 1380);
    feed(&e, ACK, PISS + 1, una + 5 * 1380, 512, nullptr, 0, 50);
    ASSERT_TRUE(!e.s->c[e.id].in_recovery && rs_utcp_next_timer(e.s) == UINT64_MAX);
    free(e.s);
    return 0;
}

/* A LAN round trip under 1 ms: samples of 0 ms must still count as an estimate, so new data
 * acknowledged after timeouts drops the doubled RTO back to the floor. (It stayed doubled while
 * the smoothed RTT was 0: a lossy upload stalled for 13+ s between steps.) */
static int test_lan_rtt_backoff(void) {
    env_t e = { 0 };
    e.s = new_stack();
    ASSERT_TRUE(e.s != nullptr);
    e.id = rs_utcp_connect(e.s, PEER, PPORT, 0);
    ASSERT_TRUE(e.id >= 0 && next_out(&e, 0));
    e.lport = e.last.sport;
    e.iss = e.last.seq;
    feed(&e, SYN | ACK, PISS, e.iss + 1, 65535, nullptr, 0, 0);    /* RTT 0 ms */
    ASSERT_TRUE(next_out(&e, 0) && !next_out(&e, 0));
    uint32_t una = e.iss + 1;
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "a", 1) == 1 && next_out(&e, 1));
    feed(&e, ACK, PISS + 1, ++una, 512, nullptr, 0, 1);            /* second sample, 0 ms */
    ASSERT_TRUE(e.s->c[e.id].rtt_seen && e.s->c[e.id].srtt == 0);
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "b", 1) == 1 && next_out(&e, 2));
    uint64_t t = 2;
    for (int i = 0; i < 3; ++i) {                                    /* three timeouts: 200, 400, 800 */
        t = rs_utcp_next_timer(e.s);
        ASSERT_TRUE(next_out(&e, t) && e.last.seq == una);
    }
    ASSERT_TRUE(e.s->c[e.id].rto == 1600);
    feed(&e, ACK, PISS + 1, ++una, 512, nullptr, 0, t);              /* the retransmission arrives */
    ASSERT_TRUE(e.s->c[e.id].rto == 200);
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "c", 1) == 1 && next_out(&e, t));
    ASSERT_TRUE(rs_utcp_next_timer(e.s) == t + 200);
    free(e.s);
    return 0;
}

/* Karn: a NewReno partial-ACK retransmission at or before the timed segment cancels the timing,
 * so the late cumulative ACK that finally covers it gives no (inflated) sample. */
static int test_karn_partial_ack(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;                                     /* RTT 10 ms */
    static uint8_t d[6 * 1380];
    memset(d, 0x3C, sizeof d);
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, d, 5 * 1380) == 5 * 1380);
    while (next_out(&e, 20)) {}
    uint32_t una = e.iss + 1;
    feed(&e, ACK, PISS + 1, una + 1380, 512, nullptr, 0, 30);       /* timed first segment: sample 10 ms */
    uint32_t srtt0 = e.s->c[e.id].srtt;
    for (int i = 0; i < 3; ++i) feed(&e, ACK, PISS + 1, una + 1380, 512, nullptr, 0, 31);
    ASSERT_TRUE(next_out(&e, 31) && e.last.seq == una + 1380);       /* fast retransmit */
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, d, 1380) == 1380);
    ASSERT_TRUE(next_out(&e, 32) && e.last.seq == una + 5 * 1380);   /* new data: timed */
    ASSERT_TRUE(e.s->c[e.id].rtt_active);
    feed(&e, ACK, PISS + 1, una + 3 * 1380, 512, nullptr, 0, 40);   /* partial ACK */
    ASSERT_TRUE(next_out(&e, 40) && e.last.seq == una + 3 * 1380);
    ASSERT_TRUE(!e.s->c[e.id].rtt_active);
    feed(&e, ACK, PISS + 1, una + 6 * 1380, 512, nullptr, 0, 4000); /* covers the timed byte late */
    ASSERT_TRUE(e.s->c[e.id].srtt == srtt0);
    free(e.s);
    return 0;
}

static int test_zero_window(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint32_t una = e.iss + 1;
    feed(&e, ACK, PISS + 1, una, 0, nullptr, 0, 20);              /* window closed */
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "abcdef", 6) == 6);
    ASSERT_TRUE(!next_out(&e, 20));
    uint64_t at = rs_utcp_next_timer(e.s);
    ASSERT_TRUE(at != UINT64_MAX && at > 20);
    ASSERT_TRUE(next_out(&e, at) && e.last.len == 1 && e.last.seq == una);   /* probe */
    feed(&e, ACK, PISS + 1, una, 0, nullptr, 0, at + 5);          /* still closed */
    uint64_t at2 = rs_utcp_next_timer(e.s);
    ASSERT_TRUE(next_out(&e, at2) && e.last.len == 1 && e.last.seq == una);
    feed(&e, ACK, PISS + 1, una + 1, 512, nullptr, 0, at2 + 5);   /* opened; probe byte taken */
    ASSERT_TRUE(next_out(&e, at2 + 5) && e.last.seq == una + 1 && e.last.len == 5);
    free(e.s);
    return 0;
}

static int test_filters(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint8_t b[256];
    rs_utcp_stats_t before = e.s->stats;
    size_t n = mk(b, PEER, LOCAL, PPORT, (uint16_t)(e.lport + 1), ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    rs_utcp_input(e.s, b, n, 20);                                  /* other port */
    n = mk(b, PEER + 9, LOCAL, PPORT, e.lport, ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    rs_utcp_input(e.s, b, n, 20);                                  /* other source */
    n = mk(b, PEER, LOCAL + 1, PPORT, e.lport, ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    rs_utcp_input(e.s, b, n, 20);                                  /* not our address */
    ASSERT_TRUE(e.s->stats.drop_not_ours == before.drop_not_ours + 3);
    n = mk(b, PEER, LOCAL, PPORT, e.lport, ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    b[n - 1] ^= 0x40;
    rs_utcp_input(e.s, b, n, 20);
    ASSERT_TRUE(e.s->stats.drop_checksum == before.drop_checksum + 1);
    n = mk(b, PEER, LOCAL, PPORT, e.lport, ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    b[6] = 0x20;                                                   /* MF */
    p16(b + 10, 0); p16(b + 10, (uint16_t)~t_fold(t_sum(0, b, 20)));
    rs_utcp_input(e.s, b, n, 20);
    ASSERT_TRUE(e.s->stats.drop_fragment == before.drop_fragment + 1);
    n = mk(b, PEER, LOCAL, PPORT, e.lport, ACK, PISS + 1, e.iss + 1, 512, "z", 1, false);
    b[9] = 17; p16(b + 10, 0); p16(b + 10, (uint16_t)~t_fold(t_sum(0, b, 20)));
    rs_utcp_input(e.s, b, n, 20);
    ASSERT_TRUE(e.s->stats.drop_not_tcp == before.drop_not_tcp + 1);
    rs_utcp_input(e.s, b, 19, 20);
    ASSERT_TRUE(e.s->stats.drop_ip == before.drop_ip + 1);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 0);
    /* out-of-window data is not taken; an exact RST closes, an in-window one gets a challenge ACK */
    feed(&e, ACK, PISS + 1 + 5000000, e.iss + 1, 512, "z", 1, 21);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).readable == 0 && next_out(&e, 21) && e.last.ack == PISS + 1);
    feed(&e, RST, PISS + 50, 0, 0, nullptr, 0, 22);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_OPEN && next_out(&e, 22) && e.last.flags == ACK);
    feed(&e, SYN, PISS + 1, 0, 512, nullptr, 0, 23);               /* SYN on an open connection */
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_OPEN && next_out(&e, 23));
    feed(&e, RST, PISS + 1, 0, 0, nullptr, 0, 24);
    rs_utcp_status_t st = rs_utcp_status(e.s, e.id);
    ASSERT_TRUE(st.phase == RS_UTCP_CLOSED && st.err == RS_UTCP_ERR_RESET);
    free(e.s);
    return 0;
}

static int test_close(void) {
    /* active close: FIN, its ACK, the peer's FIN, TIME_WAIT, then the slot is free */
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint32_t una = e.iss + 1;
    ASSERT_TRUE(rs_utcp_write(e.s, e.id, "bye", 3) == 3);
    rs_utcp_close(e.s, e.id, 20);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).phase == RS_UTCP_CLOSED);   /* the id is gone for the owner */
    ASSERT_TRUE(next_out(&e, 20) && (e.last.flags & FIN) && e.last.len == 3 && e.last.seq == una);
    feed(&e, ACK, PISS + 1, una + 4, 512, nullptr, 0, 30);
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_FIN_WAIT_2);
    feed(&e, ACK | FIN, PISS + 1, una + 4, 512, nullptr, 0, 40);
    ASSERT_TRUE(next_out(&e, 40) && e.last.ack == PISS + 2);
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_TIME_WAIT);
    ASSERT_TRUE(!next_out(&e, 2039));
    ASSERT_TRUE(!next_out(&e, 2040) && e.s->c[e.id].st == RS_UTCP_ST_FREE);
    free(e.s);

    /* passive close: the peer's FIN gives eof after the data; our FIN; its ACK frees the slot */
    if (establish(&e)) return 1;
    una = e.iss + 1;
    feed(&e, ACK | PSH | FIN, PISS + 1, una, 512, "end", 3, 20);
    rs_utcp_status_t st = rs_utcp_status(e.s, e.id);
    ASSERT_TRUE(st.readable == 3 && !st.eof);
    ASSERT_TRUE(next_out(&e, 20) && e.last.ack == PISS + 5);
    char buf[8];
    ASSERT_TRUE(rs_utcp_read(e.s, e.id, buf, sizeof buf, 21) == 3);
    ASSERT_TRUE(rs_utcp_status(e.s, e.id).eof);
    rs_utcp_close(e.s, e.id, 22);
    ASSERT_TRUE(next_out(&e, 22) && (e.last.flags & FIN) && e.last.seq == una);
    feed(&e, ACK, PISS + 5, una + 1, 512, nullptr, 0, 30);
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_FREE);
    free(e.s);

    /* close with unread data aborts with RST */
    if (establish(&e)) return 1;
    feed(&e, ACK | PSH, PISS + 1, e.iss + 1, 512, "unread", 6, 20);
    rs_utcp_close(e.s, e.id, 21);
    ASSERT_TRUE(next_out(&e, 21) && (e.last.flags & RST));
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_FREE);
    free(e.s);

    /* all slots busy: a connection in TIME_WAIT is reused (new port), nothing else is */
    if (establish(&e)) return 1;
    rs_utcp_close(e.s, e.id, 20);
    ASSERT_TRUE(next_out(&e, 20) && (e.last.flags & FIN));
    feed(&e, ACK | FIN, PISS + 1, e.iss + 2, 512, nullptr, 0, 30);
    ASSERT_TRUE(e.s->c[e.id].st == RS_UTCP_ST_TIME_WAIT);
    uint16_t old_port = e.s->c[e.id].lport;
    for (int i = 0; i < RS_UTCP_MAX_CONN - 1; ++i) ASSERT_TRUE(rs_utcp_connect(e.s, PEER, PPORT, 40) >= 0);
    int again = rs_utcp_connect(e.s, PEER, PPORT, 41);
    ASSERT_TRUE(again == e.id && e.s->c[again].st == RS_UTCP_ST_SYN_SENT && e.s->c[again].lport != old_port);
    ASSERT_TRUE(rs_utcp_connect(e.s, PEER, PPORT, 42) < 0);
    free(e.s);
    return 0;
}

static int test_fuzz(void) {
    env_t e = { 0 };
    if (establish(&e)) return 1;
    uint64_t x = 0x9E3779B97F4A7C15ull;
    uint8_t b[1600], pay[1400];
    for (size_t k = 0; k < sizeof pay; ++k) pay[k] = (uint8_t)(k * 29u);
    for (int i = 0; i < 40000; ++i) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        size_t n;
        if (i & 1) {                    /* a valid segment with some bits flipped */
            n = mk(b, PEER, LOCAL, PPORT, e.lport, (uint8_t)(x >> 8), PISS + 1 + (uint32_t)(x >> 20) % 70000u,
                   (uint32_t)(x >> 32), (uint16_t)x, pay, (size_t)(x % 1300u), (x >> 40) & 1u);
            for (int k = 0; k < (int)(x % 4u); ++k) b[(x >> (8 * k)) % n] ^= (uint8_t)(1u << k);
        } else {                        /* noise */
            n = (size_t)(x % sizeof b);
            for (size_t k = 0; k < n; ++k) b[k] = (uint8_t)(x >> (k % 56));
        }
        rs_utcp_input(e.s, b, n, 20u + (uint64_t)i);
        uint8_t out[2048];
        for (int k = 0; k < 4 && rs_utcp_output(e.s, 20u + (uint64_t)i, out, sizeof out); ++k) {}
        const rs_utcp_conn_t *c = &e.s->c[e.id];
        ASSERT_TRUE(c->rcv_len <= RS_UTCP_RCV_CAP && c->snd_len <= RS_UTCP_SND_CAP && c->ooo_n <= RS_UTCP_OOO_MAX);
        if (rs_utcp_status(e.s, e.id).readable) {
            char tmp[4096];
            (void)rs_utcp_read(e.s, e.id, tmp, sizeof tmp, 20u + (uint64_t)i);
        }
    }
    free(e.s);
    return 0;
}

/* Bulk both ways over a link with loss and delay. The peer is a plain go-back-N TCP: it
 * accepts only in-order data, acknowledges cumulatively, retransmits from its oldest unacked
 * byte after 300 ms without progress. */
typedef struct { uint64_t at; bool to_peer; size_t n; uint8_t b[1600]; } wire_t;

static int test_lossy_bulk(void) {
    enum { N = 300 * 1024, QMAX = 4096, DELAY = 15 };
    env_t e = { 0 };
    e.s = new_stack();
    ASSERT_TRUE(e.s != nullptr);
    e.id = rs_utcp_connect(e.s, PEER, PPORT, 0);
    uint8_t *up = malloc(N), *down = malloc(N), *got_up = malloc(N), *got_down = malloc(N);
    wire_t *q = calloc(QMAX, sizeof *q);
    ASSERT_TRUE(up && down && got_up && got_down && q);
    for (size_t i = 0; i < N; ++i) { up[i] = (uint8_t)(i * 131u >> 3); down[i] = (uint8_t)(i * 17u + 5u); }
    size_t qn = 0, up_written = 0, up_rx = 0, down_rx = 0;
    uint32_t p_rcv = 0, p_una = 0, p_nxt = 0, p_iss = PISS;   /* peer stream offsets */
    bool p_open = false;
    size_t sacked = 0;
    uint64_t p_progress = 0, x = 42;
    uint32_t c_wnd = 0;
    for (uint64_t now = 0; now < 120000 && (up_rx < N || down_rx < N); ++now) {
        if (rs_utcp_status(e.s, e.id).phase == RS_UTCP_OPEN && up_written < N)
            up_written += rs_utcp_write(e.s, e.id, up + up_written, N - up_written);
        size_t r = rs_utcp_read(e.s, e.id, got_down + down_rx, N - down_rx, now);
        down_rx += r;
        uint8_t out[2048];
        size_t n;
        while ((n = rs_utcp_output(e.s, now, out, sizeof out)) != 0) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            if (x % 100u < 10u || qn >= QMAX) continue;                 /* 10 % loss */
            q[qn] = (wire_t){ .at = now + DELAY + x % 5u, .to_peer = true, .n = n };
            memcpy(q[qn++].b, out, n);
        }
        /* deliver */
        for (size_t i = 0; i < qn;) {
            if (q[i].at > now) { ++i; continue; }
            wire_t w = q[i];
            q[i] = q[--qn];
            if (!w.to_peer) { rs_utcp_input(e.s, w.b, w.n, now); continue; }
            pkt_t k = parse(w.b, w.n);
            ASSERT_TRUE(k.ip_ok && k.tcp_ok);
            if (k.nsack) sacked++;
            e.lport = k.sport;
            bool reply = false;
            if (k.flags & SYN) { e.iss = k.seq; p_open = true; reply = true; }
            else if (p_open) {
                uint32_t off = k.seq - (e.iss + 1);
                if (k.len && off == p_rcv && p_rcv + k.len <= N) { memcpy(got_up + p_rcv, k.data, k.len); p_rcv += (uint32_t)k.len; up_rx = p_rcv; }
                if (k.len) reply = true;
                if (k.flags & ACK) {
                    uint32_t a = k.ack - (p_iss + 1);
                    if (a > p_una && a <= p_nxt) { p_una = a; p_progress = now; }
                    c_wnd = (uint32_t)k.win << RS_UTCP_RCV_WS;
                }
            }
            if (reply) {
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                if (x % 100u >= 10u && qn < QMAX) {
                    bool syn = (k.flags & SYN) != 0;
                    q[qn].n = mk(q[qn].b, PEER, LOCAL, PPORT, e.lport, syn ? (SYN | ACK) : ACK, syn ? p_iss : p_iss + 1 + p_nxt,
                                 e.iss + 1 + p_rcv, syn ? 65535 : 512, nullptr, 0, syn ? 2 : 0);
                    q[qn].at = now + DELAY; q[qn].to_peer = false; qn++;
                }
            }
        }
        /* peer sender: go-back-N after 300 ms without progress */
        if (p_open && e.s->c[e.id].st == RS_UTCP_ST_ESTABLISHED) {
            if (p_una < p_nxt && now - p_progress > 300) { p_nxt = p_una; p_progress = now; }
            while (p_nxt < N && p_nxt - p_una < (c_wnd < 40000u ? c_wnd : 40000u) && qn < QMAX) {
                uint32_t len = N - p_nxt < 1200u ? N - p_nxt : 1200u;
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                if (x % 100u >= 10u) {
                    q[qn].n = mk(q[qn].b, PEER, LOCAL, PPORT, e.lport, ACK | PSH, p_iss + 1 + p_nxt, e.iss + 1 + p_rcv,
                                 512, down + p_nxt, len, false);
                    q[qn].at = now + DELAY; q[qn].to_peer = false; qn++;
                }
                p_nxt += len;
            }
        }
    }
    ASSERT_TRUE(up_rx == N && down_rx == N);
    ASSERT_TRUE(memcmp(up, got_up, N) == 0 && memcmp(down, got_down, N) == 0);
    ASSERT_TRUE(e.s->stats.retransmits > 0);
    ASSERT_TRUE(sacked > 0);                                   /* losses on the way in were SACKed */
    free(up); free(down); free(got_up); free(got_down); free(q); free(e.s);
    return 0;
}

int test_utcp_run_all(void) {
    if (test_syn_format()) return 1;
    if (test_refused_and_bad_ack()) return 1;
    if (test_send_and_receive()) return 1;
    if (test_out_of_order()) return 1;
    if (test_sack()) return 1;
    if (test_retransmit_and_timeout()) return 1;
    if (test_fast_retransmit()) return 1;
    if (test_lan_rtt_backoff()) return 1;
    if (test_karn_partial_ack()) return 1;
    if (test_zero_window()) return 1;
    if (test_filters()) return 1;
    if (test_close()) return 1;
    if (test_fuzz()) return 1;
    if (test_lossy_bulk()) return 1;
    printf("rubraspice test_utcp: all 14 groups passed\n");
    return 0;
}
