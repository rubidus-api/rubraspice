/* SPDX-License-Identifier: MIT */
#include "rs_utcp.h"

#include <string.h>

/* Sequence-space comparisons (RFC 793, modulo 2^32). */
#define SEQ_LT(a, b)  ((int32_t)((uint32_t)(a) - (uint32_t)(b)) < 0)
#define SEQ_LEQ(a, b) ((int32_t)((uint32_t)(a) - (uint32_t)(b)) <= 0)
#define SEQ_GT(a, b)  SEQ_LT(b, a)
#define SEQ_GEQ(a, b) SEQ_LEQ(b, a)

enum { F_FIN = 0x01, F_SYN = 0x02, F_RST = 0x04, F_PSH = 0x08, F_ACK = 0x10 };
enum {
    IP_HDR = 20, TCP_HDR = 20, SYN_OPT = 12, SACK_MAX_BLOCKS = 4,
    RTO_INIT_MS = 1000, RTO_MIN_MS = 200, RTO_MAX_MS = 60000,
    SYN_RETRIES = 6, DATA_RETRIES = 15,
    DELACK_MS = 40, TIME_WAIT_MS = 2000, FIN_WAIT2_MS = 60000,
    DEFAULT_PEER_MSS = 536, INIT_CWND_SEGS = 10,
    MAX_CWND = 1 << 24,                    /* far over any peer window; never wraps to 0 */
};

/* ---- small helpers ---- */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t umin(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t umax(uint32_t a, uint32_t b) { return a > b ? a : b; }

static void grow_cwnd(rs_utcp_conn_t *c, uint32_t by) { c->cwnd = umin(c->cwnd + by, MAX_CWND); }

static uint64_t rng_next(rs_utcp_t *s) {          /* splitmix64 */
    uint64_t z = (s->rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static uint32_t sum_bytes(uint32_t sum, const uint8_t *p, size_t n) {
    for (; n > 1; p += 2, n -= 2) sum += rd16(p);
    if (n) sum += (uint32_t)p[0] << 8;
    return sum;
}

uint16_t rs_utcp_csum_fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)sum;
}

static uint32_t pseudo_sum(uint32_t src, uint32_t dst, uint16_t tcp_len) {
    return (src >> 16) + (src & 0xFFFFu) + (dst >> 16) + (dst & 0xFFFFu) + 6u + tcp_len;
}

static rs_utcp_conn_t *conn_of(rs_utcp_t *s, int id) {
    if (!s || id < 0 || id >= RS_UTCP_MAX_CONN) return nullptr;
    rs_utcp_conn_t *c = &s->c[id];
    return (c->st == RS_UTCP_ST_FREE || c->released) ? nullptr : c;
}

static bool synchronized(const rs_utcp_conn_t *c) {
    return c->st >= RS_UTCP_ST_ESTABLISHED && c->st <= RS_UTCP_ST_LAST_ACK;
}

static uint32_t data_end(const rs_utcp_conn_t *c) { return c->snd_base + c->snd_len; }

static uint32_t rcv_free(const rs_utcp_conn_t *c) { return RS_UTCP_RCV_CAP - c->rcv_len; }

static void conn_free(rs_utcp_conn_t *c) {
    c->st = RS_UTCP_ST_FREE;   /* buffers are left as they are; the next connect resets state */
    c->released = false;
}

/* The connection ended (RST, timeout, last ACK): a released slot is freed, otherwise it waits
 * for the owner to look at the status and close it. */
static void conn_closed(rs_utcp_conn_t *c, rs_utcp_err_t err) {
    if (err != RS_UTCP_ERR_NONE && c->err == RS_UTCP_ERR_NONE) c->err = (uint8_t)err;
    c->st = RS_UTCP_ST_CLOSED;
    c->rto_at = c->persist_at = c->delack_at = c->linger_at = 0;
    c->ack_now = c->rexmit_one = c->syn_due = c->persist_fire = false;
    if (c->released) conn_free(c);
}

/* ---- timers ---- */

static void rtt_sample(rs_utcp_conn_t *c, uint32_t r) {
    if (!c->rtt_seen) {
        c->rtt_seen = true;
        c->srtt = r;
        c->rttvar = r / 2;
    } else {
        uint32_t d = c->srtt > r ? c->srtt - r : r - c->srtt;
        c->rttvar = (3u * c->rttvar + d) / 4u;
        c->srtt = (7u * c->srtt + r) / 8u;
    }
    uint32_t rto = c->srtt + umax(4u * c->rttvar, 10u);
    c->rto = umin(umax(rto, RTO_MIN_MS), RTO_MAX_MS);
}

/* RTO runs while anything sent is unacknowledged. */
static void rearm(rs_utcp_conn_t *c, uint64_t now) {
    if (SEQ_GT(c->snd_max, c->snd_una)) {
        if (!c->rto_at) c->rto_at = now + c->rto;
        c->persist_at = 0;
    } else {
        c->rto_at = 0;
        if (c->snd_wnd == 0 && SEQ_LT(c->snd_nxt, data_end(c)) && !c->persist_at)
            c->persist_at = now + c->rto;
    }
}

static void timers(rs_utcp_conn_t *c, rs_utcp_stats_t *stats, uint64_t now) {
    if (c->linger_at && now >= c->linger_at) {           /* TIME_WAIT or FIN_WAIT_2 ran out */
        conn_closed(c, RS_UTCP_ERR_NONE);
        return;
    }
    if (c->rto_at && now >= c->rto_at) {
        c->rto_at = 0;
        if (c->st == RS_UTCP_ST_SYN_SENT) {
            if (++c->retries > SYN_RETRIES) { stats->timeouts++; conn_closed(c, RS_UTCP_ERR_TIMEOUT); return; }
            c->syn_due = true;
        } else {
            if (++c->retries > DATA_RETRIES) { stats->timeouts++; conn_closed(c, RS_UTCP_ERR_TIMEOUT); return; }
            uint32_t flight = c->snd_max - c->snd_una;
            c->ssthresh = umax(flight / 2u, 2u * c->mss);
            c->cwnd = c->mss;
            c->snd_nxt = c->snd_una;                       /* go back N */
            c->in_recovery = false;
            c->dupacks = 0;
            c->persist_fire = c->snd_wnd == 0;             /* a lost window probe is sent again */
        }
        c->rtt_active = false;                             /* Karn */
        c->rto = umin(c->rto * 2u, RTO_MAX_MS);
    }
    if (c->persist_at && now >= c->persist_at) {
        c->persist_at = 0;
        c->persist_fire = true;
        c->rto = umin(c->rto * 2u, RTO_MAX_MS);
    }
    if (c->delack_at && now >= c->delack_at) {
        c->delack_at = 0;
        c->ack_now = true;
    }
}

/* ---- output ---- */

static void snd_copy(const rs_utcp_conn_t *c, uint32_t seq, uint8_t *dst, uint32_t n) {
    uint32_t off = (c->snd_head + (seq - c->snd_base)) % RS_UTCP_SND_CAP;
    uint32_t first = umin(n, RS_UTCP_SND_CAP - off);
    memcpy(dst, c->snd_buf + off, first);
    if (n > first) memcpy(dst + first, c->snd_buf, n - first);
}

static uint16_t adv_window(rs_utcp_conn_t *c, bool syn) {
    uint32_t free = rcv_free(c);
    uint32_t w = syn ? umin(free, 0xFFFFu) : umin(free >> c->rcv_ws, 0xFFFFu);
    /* never shrink the right edge already advertised */
    uint32_t edge = c->rcv_nxt + (syn ? w : (w << c->rcv_ws));
    if (!syn && SEQ_LT(edge, c->rcv_adv)) {
        w = umin((c->rcv_adv - c->rcv_nxt) >> c->rcv_ws, 0xFFFFu);
        edge = c->rcv_adv;
    }
    c->rcv_adv = edge;
    return (uint16_t)w;
}

/* SACK blocks (RFC 2018) for an ACK: the block holding the latest out-of-order segment
 * first, then the rest nearest rcv_nxt first. Returns the count. */
static size_t sack_blocks(const rs_utcp_conn_t *c, uint32_t s_out[SACK_MAX_BLOCKS], uint32_t e_out[SACK_MAX_BLOCKS]) {
    size_t k = 0;
    int first = -1;
    for (uint8_t i = 0; i < c->ooo_n; ++i)
        if (SEQ_LEQ(c->ooo_s[i], c->ooo_recent) && SEQ_LT(c->ooo_recent, c->ooo_e[i])) first = i;
    if (first >= 0) { s_out[k] = c->ooo_s[first]; e_out[k] = c->ooo_e[first]; k++; }
    bool used[RS_UTCP_OOO_MAX] = { 0 };
    if (first >= 0) used[first] = true;
    while (k < SACK_MAX_BLOCKS) {
        int best = -1;
        for (uint8_t i = 0; i < c->ooo_n; ++i)
            if (!used[i] && (best < 0 || SEQ_LT(c->ooo_s[i], c->ooo_s[best]))) best = i;
        if (best < 0) break;
        used[best] = true;
        s_out[k] = c->ooo_s[best]; e_out[k] = c->ooo_e[best]; k++;
    }
    return k;
}

/* Builds one IPv4+TCP packet; payload from the send ring at seq. Returns its length. */
static size_t build(rs_utcp_t *s, rs_utcp_conn_t *c, uint8_t flags, uint32_t seq, uint32_t n,
                    uint8_t *out) {
    size_t opt = (flags & F_SYN) ? SYN_OPT : 0;
    uint32_t sk_s[SACK_MAX_BLOCKS], sk_e[SACK_MAX_BLOCKS];
    size_t sk = 0;
    if (!(flags & (F_SYN | F_RST)) && c->sack_ok && c->ooo_n > 0 && c->st != RS_UTCP_ST_SYN_SENT) {
        sk = sack_blocks(c, sk_s, sk_e);
        while (sk > 0 && n + 4u + 8u * sk > c->mss) sk--;   /* never past the MTU */
        if (sk) opt = 4u + 8u * sk;                         /* NOP NOP kind len + blocks */
    }
    size_t tcp_len = TCP_HDR + opt + n, total = IP_HDR + tcp_len;
    uint8_t *ip = out, *t = out + IP_HDR;
    memset(out, 0, IP_HDR + TCP_HDR + opt);
    ip[0] = 0x45;
    wr16(ip + 2, (uint16_t)total);
    wr16(ip + 4, s->ip_id++);
    wr16(ip + 6, 0x4000);                                  /* DF */
    ip[8] = 64;
    ip[9] = 6;
    wr32(ip + 12, s->local_ip);
    wr32(ip + 16, c->rip);
    wr16(ip + 10, (uint16_t)~rs_utcp_csum_fold(sum_bytes(0, ip, IP_HDR)));

    wr16(t, c->lport);
    wr16(t + 2, c->rport);
    wr32(t + 4, seq);
    bool ack = !(flags & F_SYN) || c->st != RS_UTCP_ST_SYN_SENT;
    if (ack && c->st != RS_UTCP_ST_SYN_SENT) { flags |= F_ACK; wr32(t + 8, c->rcv_nxt); }
    t[12] = (uint8_t)(((TCP_HDR + opt) / 4u) << 4);
    t[13] = flags;
    wr16(t + 14, (flags & F_RST) ? 0 : adv_window(c, (flags & F_SYN) != 0));
    if (flags & F_SYN) {
        t[20] = 2; t[21] = 4; wr16(t + 22, s->mss);       /* MSS */
        t[24] = 1;                                         /* NOP */
        t[25] = 3; t[26] = 3; t[27] = RS_UTCP_RCV_WS;     /* window scale */
        t[28] = 1; t[29] = 1; t[30] = 4; t[31] = 2;       /* NOP NOP SACK-permitted */
    } else if (sk) {
        t[20] = 1; t[21] = 1; t[22] = 5; t[23] = (uint8_t)(2u + 8u * sk);
        for (size_t i = 0; i < sk; ++i) { wr32(t + 24 + 8 * i, sk_s[i]); wr32(t + 28 + 8 * i, sk_e[i]); }
    }
    if (n) snd_copy(c, seq, t + TCP_HDR + opt, n);
    uint32_t sum = pseudo_sum(s->local_ip, c->rip, (uint16_t)tcp_len);
    wr16(t + 16, (uint16_t)~rs_utcp_csum_fold(sum_bytes(sum, t, tcp_len)));
    if (flags & F_ACK) { c->ack_now = false; c->delack_at = 0; c->ack_segs = 0; }
    s->stats.out_packets++;
    return total;
}

static uint32_t fin_seq(const rs_utcp_conn_t *c) { return data_end(c); }

/* `start`..`end` was just sent. Karn: a retransmission at or before the timed byte means the
 * ACK that covers it may answer the retransmission or have waited for it, so the sample is
 * dropped (as Linux does when retransmitted data is acknowledged). */
static void note_sent(rs_utcp_conn_t *c, uint32_t start, uint32_t end, bool fresh, uint64_t now) {
    if (!fresh && c->rtt_active && SEQ_LEQ(start, c->rtt_seq)) c->rtt_active = false;
    if (fresh && !c->rtt_active) { c->rtt_active = true; c->rtt_seq = end - 1u; c->rtt_t0 = now; }
    if (SEQ_GT(end, c->snd_nxt)) c->snd_nxt = end;
    if (SEQ_GT(end, c->snd_max)) c->snd_max = end;
    rearm(c, now);
}

/* The next packet of one connection, or 0. */
static size_t produce(rs_utcp_t *s, rs_utcp_conn_t *c, uint64_t now, uint8_t *out) {
    if (c->rst_pending) {
        c->rst_pending = false;
        size_t n = build(s, c, F_RST | F_ACK, c->snd_nxt, 0, out);
        conn_closed(c, RS_UTCP_ERR_ABORTED);
        return n;
    }
    if (c->st == RS_UTCP_ST_SYN_SENT) {
        if (!c->syn_due) return 0;
        c->syn_due = false;
        c->syn_t0 = now;
        size_t n = build(s, c, F_SYN, c->iss, 0, out);
        if (SEQ_LEQ(c->snd_max, c->iss)) c->snd_max = c->iss + 1u;
        c->snd_nxt = c->iss + 1u;
        c->rto_at = now + c->rto;
        return n;
    }
    if (!synchronized(c)) return 0;

    uint32_t end = data_end(c);
    bool fin_pending = c->fin_queued;
    uint32_t mss = c->mss;

    if (c->rexmit_one) {                                    /* fast retransmit / partial ACK */
        c->rexmit_one = false;
        if (SEQ_LT(c->snd_una, end)) {
            uint32_t n = umin(mss, end - c->snd_una);
            size_t len = build(s, c, F_PSH, c->snd_una, n, out);
            note_sent(c, c->snd_una, c->snd_una + n, false, now);
            s->stats.retransmits++;
            return len;
        }
        if (fin_pending && c->snd_una == fin_seq(c)) {
            size_t len = build(s, c, F_FIN, c->snd_una, 0, out);
            note_sent(c, c->snd_una, c->snd_una + 1u, false, now);
            return len;
        }
    }

    if (SEQ_LT(c->snd_nxt, end)) {
        uint32_t flight = c->snd_nxt - c->snd_una;
        uint32_t wnd = umin(c->cwnd, c->snd_wnd);
        uint32_t usable = wnd > flight ? wnd - flight : 0;
        if (usable == 0 && c->persist_fire) usable = 1;     /* zero-window probe */
        uint32_t n = umin(umin(end - c->snd_nxt, usable), mss);
        if (n > 0) {
            c->persist_fire = false;
            bool fresh = c->snd_nxt == c->snd_max;
            uint8_t flags = F_PSH;
            uint32_t seq = c->snd_nxt;
            uint32_t seg_end = seq + n;
            if (fin_pending && seg_end == end && usable > n) { flags |= F_FIN; seg_end++; }
            size_t len = build(s, c, flags, seq, n, out);
            if (!fresh) s->stats.retransmits++;
            note_sent(c, seq, seg_end, fresh, now);
            return len;
        }
        rearm(c, now);                                      /* blocked by a zero window: persist */
    } else if (fin_pending && c->snd_nxt == end) {          /* FIN after all data */
        if (SEQ_GT(c->snd_max, end)) s->stats.retransmits++;
        size_t len = build(s, c, F_FIN, end, 0, out);
        note_sent(c, end, end + 1u, false, now);
        return len;
    }
    c->persist_fire = false;

    if (c->ack_now) return build(s, c, 0, c->snd_nxt, 0, out);
    return 0;
}

size_t rs_utcp_output(rs_utcp_t *s, uint64_t now, uint8_t *out, size_t cap) {
    if (!s || !out || cap < s->mtu) return 0;
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i)
        if (s->c[i].st != RS_UTCP_ST_FREE) timers(&s->c[i], &s->stats, now);
    for (int k = 0; k < RS_UTCP_MAX_CONN; ++k) {
        uint32_t i = (s->rr + (uint32_t)k) % RS_UTCP_MAX_CONN;
        rs_utcp_conn_t *c = &s->c[i];
        if (c->st == RS_UTCP_ST_FREE) continue;
        size_t n = produce(s, c, now, out);
        if (n) { s->rr = i + 1u; return n; }
    }
    return 0;
}

static bool has_work(const rs_utcp_conn_t *c) {
    if (c->rst_pending || c->ack_now || c->rexmit_one || c->syn_due || c->persist_fire) return true;
    if (c->st == RS_UTCP_ST_SYN_SENT || !synchronized(c)) return false;
    uint32_t end = data_end(c);
    if (SEQ_LT(c->snd_nxt, end)) {
        uint32_t flight = c->snd_nxt - c->snd_una;
        uint32_t wnd = umin(c->cwnd, c->snd_wnd);
        return wnd > flight;
    }
    return c->fin_queued && c->snd_nxt == end;
}

uint64_t rs_utcp_next_timer(const rs_utcp_t *s) {
    uint64_t t = UINT64_MAX;
    if (!s) return t;
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i) {
        const rs_utcp_conn_t *c = &s->c[i];
        if (c->st == RS_UTCP_ST_FREE) continue;
        if (has_work(c)) return 0;
        const uint64_t ts[] = { c->rto_at, c->persist_at, c->delack_at, c->linger_at };
        for (size_t k = 0; k < sizeof ts / sizeof ts[0]; ++k)
            if (ts[k] && ts[k] < t) t = ts[k];
    }
    return t;
}

/* ---- input ---- */

typedef struct {
    uint32_t seq, ack;
    uint8_t flags;
    uint16_t win, mss;
    int ws;                      /* -1: no window-scale option */
    bool sack_ok;
    const uint8_t *data;
    uint32_t len;
} seg_t;

static bool parse_options(const uint8_t *o, size_t n, seg_t *g) {
    size_t i = 0;
    while (i < n) {
        uint8_t kind = o[i];
        if (kind == 0) break;
        if (kind == 1) { i++; continue; }
        if (i + 1 >= n) return false;
        uint8_t l = o[i + 1];
        if (l < 2 || i + l > n) return false;
        if (kind == 2 && l == 4) g->mss = rd16(o + i + 2);
        if (kind == 3 && l == 3) g->ws = o[i + 2] > 14 ? 14 : o[i + 2];
        if (kind == 4 && l == 2) g->sack_ok = true;
        i += l;
    }
    return true;
}

static void ooo_add(rs_utcp_conn_t *c, uint32_t a, uint32_t b) {
    for (uint8_t i = 0; i < c->ooo_n; ++i) {            /* merge with any overlap or touch */
        if (SEQ_LEQ(a, c->ooo_e[i]) && SEQ_GEQ(b, c->ooo_s[i])) {
            uint32_t na = SEQ_LT(a, c->ooo_s[i]) ? a : c->ooo_s[i];
            uint32_t nb = SEQ_GT(b, c->ooo_e[i]) ? b : c->ooo_e[i];
            c->ooo_s[i] = c->ooo_s[--c->ooo_n];
            c->ooo_e[i] = c->ooo_e[c->ooo_n];
            ooo_add(c, na, nb);
            return;
        }
    }
    if (c->ooo_n < RS_UTCP_OOO_MAX) {
        c->ooo_s[c->ooo_n] = a;
        c->ooo_e[c->ooo_n] = b;
        c->ooo_n++;
        return;
    }
    /* Full: keep the intervals nearest rcv_nxt, which fill the gap first. The one given up
     * stays in the ring untracked, and the peer sends it again. */
    uint8_t far = 0;
    for (uint8_t i = 1; i < c->ooo_n; ++i)
        if (SEQ_GT(c->ooo_s[i], c->ooo_s[far])) far = i;
    if (SEQ_LT(a, c->ooo_s[far])) {
        c->ooo_s[far] = a;
        c->ooo_e[far] = b;
    }
}

static void ooo_pull(rs_utcp_conn_t *c) {
    bool moved = true;
    while (moved) {
        moved = false;
        for (uint8_t i = 0; i < c->ooo_n; ++i) {
            if (SEQ_LEQ(c->ooo_s[i], c->rcv_nxt)) {
                if (SEQ_GT(c->ooo_e[i], c->rcv_nxt)) {
                    c->rcv_len += c->ooo_e[i] - c->rcv_nxt;
                    c->rcv_nxt = c->ooo_e[i];
                }
                c->ooo_s[i] = c->ooo_s[--c->ooo_n];
                c->ooo_e[i] = c->ooo_e[c->ooo_n];
                moved = true;
                break;
            }
        }
    }
}

static void rcv_put(rs_utcp_conn_t *c, uint32_t seq, const uint8_t *p, uint32_t n) {
    uint32_t off = (c->rcv_head + c->rcv_len + (seq - c->rcv_nxt)) % RS_UTCP_RCV_CAP;
    uint32_t first = umin(n, RS_UTCP_RCV_CAP - off);
    memcpy(c->rcv_buf + off, p, first);
    if (n > first) memcpy(c->rcv_buf, p + first, n - first);
}

static void peer_fin_now(rs_utcp_conn_t *c, uint64_t now) {
    c->rcv_nxt++;
    c->peer_fin = true;
    c->fin_ooo = false;
    c->ack_now = true;
    switch (c->st) {
    case RS_UTCP_ST_ESTABLISHED: c->st = RS_UTCP_ST_CLOSE_WAIT; break;
    case RS_UTCP_ST_FIN_WAIT_1:  c->st = RS_UTCP_ST_CLOSING; break;
    case RS_UTCP_ST_FIN_WAIT_2:  c->st = RS_UTCP_ST_TIME_WAIT; c->linger_at = now + TIME_WAIT_MS; break;
    default: break;
    }
}

static void on_ack(rs_utcp_t *s, rs_utcp_conn_t *c, const seg_t *g, uint32_t seg_len, uint64_t now) {
    uint32_t ack = g->ack;
    uint32_t new_wnd = (uint32_t)g->win << c->snd_ws;
    bool wnd_same = new_wnd == c->snd_wnd;

    if (SEQ_GT(ack, c->snd_una)) {
        uint32_t acked = ack - c->snd_una;
        uint32_t end = data_end(c);
        uint32_t dack_to = SEQ_LT(ack, end) ? ack : end;
        if (SEQ_GT(dack_to, c->snd_base)) {
            uint32_t d = dack_to - c->snd_base;
            c->snd_head = (c->snd_head + d) % RS_UTCP_SND_CAP;
            c->snd_len -= d;
            c->snd_base += d;
        }
        c->snd_una = ack;
        if (SEQ_LT(c->snd_nxt, c->snd_una)) c->snd_nxt = c->snd_una;
        if (c->rtt_active && SEQ_GT(ack, c->rtt_seq)) {
            c->rtt_active = false;
            rtt_sample(c, (uint32_t)(now - c->rtt_t0));
        } else {
            /* New data acknowledged: the peer is reachable, so drop the exponential backoff
             * (RFC 6298 5.7). Otherwise a transfer's tail, which has no fresh segment to time,
             * keeps a doubled RTO up to the 60 s cap. `rtt_seen`, not `srtt`, says whether there
             * is an estimate: on a LAN the smoothed RTT rounds to 0 ms. */
            c->rto = c->rtt_seen ? umin(umax(c->srtt + umax(4u * c->rttvar, 10u), RTO_MIN_MS), RTO_MAX_MS)
                                 : RTO_INIT_MS;
        }
        c->retries = 0;
        c->rto_at = 0;
        if (c->in_recovery) {
            if (SEQ_GEQ(ack, c->recover)) {
                c->in_recovery = false;
                c->cwnd = c->ssthresh;
            } else {                                         /* NewReno partial ACK */
                c->rexmit_one = true;
                c->cwnd = c->cwnd > acked ? c->cwnd - acked + c->mss : c->mss;
            }
        } else if (c->cwnd < c->ssthresh) {
            grow_cwnd(c, umin(acked, c->mss));
        } else {
            grow_cwnd(c, umax(c->mss * c->mss / c->cwnd, 1u));
        }
        c->dupacks = 0;
        if (c->fin_queued && SEQ_GT(ack, fin_seq(c))) {    /* our FIN is acknowledged */
            if (c->st == RS_UTCP_ST_FIN_WAIT_1) {
                c->st = RS_UTCP_ST_FIN_WAIT_2;
                if (c->released) c->linger_at = now + FIN_WAIT2_MS;
            } else if (c->st == RS_UTCP_ST_CLOSING) {
                c->st = RS_UTCP_ST_TIME_WAIT;
                c->linger_at = now + TIME_WAIT_MS;
            } else if (c->st == RS_UTCP_ST_LAST_ACK) {
                conn_closed(c, RS_UTCP_ERR_NONE);
                return;
            }
        }
    } else if (ack == c->snd_una && seg_len == 0 && wnd_same && SEQ_GT(c->snd_max, c->snd_una)) {
        if (++c->dupacks == 3 && !c->in_recovery) {
            uint32_t flight = c->snd_max - c->snd_una;
            c->ssthresh = umax(flight / 2u, 2u * c->mss);
            c->recover = c->snd_max;
            c->in_recovery = true;
            c->rexmit_one = true;
            c->rtt_active = false;
            c->cwnd = c->ssthresh + 3u * c->mss;
            s->stats.fast_retransmits++;
        } else if (c->dupacks > 3 && c->in_recovery) {
            grow_cwnd(c, c->mss);
        }
    }
    if (SEQ_LT(c->snd_wl1, g->seq) || (c->snd_wl1 == g->seq && SEQ_LEQ(c->snd_wl2, ack))) {
        c->snd_wnd = new_wnd;
        c->snd_wl1 = g->seq;
        c->snd_wl2 = ack;
        if (new_wnd) c->persist_at = 0;
    }
    rearm(c, now);
}

static void on_data(rs_utcp_conn_t *c, const seg_t *g, uint64_t now) {
    uint32_t seq = g->seq, n = g->len;
    const uint8_t *p = g->data;
    bool fin = (g->flags & F_FIN) != 0;
    uint32_t fin_at = g->seq + g->len;
    bool data_ok = c->st == RS_UTCP_ST_ESTABLISHED || c->st == RS_UTCP_ST_FIN_WAIT_1 ||
                   c->st == RS_UTCP_ST_FIN_WAIT_2;
    if (!data_ok) { n = 0; fin = fin && c->st != RS_UTCP_ST_TIME_WAIT && !c->peer_fin; }
    if (c->st == RS_UTCP_ST_TIME_WAIT && (g->flags & F_FIN)) {   /* our last ACK was lost */
        c->ack_now = true;
        c->linger_at = now + TIME_WAIT_MS;
        return;
    }

    if (n > 0 && c->released) {                       /* nobody will read it: abort */
        c->rst_pending = true;
        return;
    }
    if (n > 0 && SEQ_LT(seq, c->rcv_nxt)) {
        uint32_t skip = c->rcv_nxt - seq;
        if (skip >= n) { n = 0; c->ack_now = true; }
        else { p += skip; n -= skip; seq = c->rcv_nxt; }
    }
    if (n > 0) {
        uint32_t right = c->rcv_nxt + rcv_free(c);
        if (SEQ_GEQ(seq, right)) { n = 0; fin = false; c->ack_now = true; }
        else if (SEQ_GT(seq + n, right)) { n = right - seq; fin = false; }
    }
    if (n > 0) {
        rcv_put(c, seq, p, n);
        if (seq == c->rcv_nxt) {
            bool had_gap = c->ooo_n > 0;
            c->rcv_nxt += n;
            c->rcv_len += n;
            ooo_pull(c);
            if (had_gap || ++c->ack_segs >= 2) c->ack_now = true;
            else if (!c->delack_at) c->delack_at = now + DELACK_MS;
        } else {
            ooo_add(c, seq, seq + n);
            c->ooo_recent = seq;
            c->ack_now = true;                          /* duplicate ACK tells the gap (and SACK where it lies) */
        }
    }
    if (fin) {
        if (fin_at == c->rcv_nxt) peer_fin_now(c, now);
        else if (SEQ_GT(fin_at, c->rcv_nxt)) { c->fin_ooo = true; c->rcv_fin_seq = fin_at; c->ack_now = true; }
    }
    if (c->fin_ooo && c->rcv_fin_seq == c->rcv_nxt) peer_fin_now(c, now);
}

static bool acceptable(const rs_utcp_conn_t *c, uint32_t seq, uint32_t seg_len) {
    uint32_t w = rcv_free(c);
    if (seg_len == 0) return w == 0 ? seq == c->rcv_nxt : (SEQ_GEQ(seq, c->rcv_nxt) && SEQ_LT(seq, c->rcv_nxt + w));
    if (w == 0) return false;
    uint32_t last = seq + seg_len - 1u;
    return (SEQ_GEQ(seq, c->rcv_nxt) && SEQ_LT(seq, c->rcv_nxt + w)) ||
           (SEQ_GEQ(last, c->rcv_nxt) && SEQ_LT(last, c->rcv_nxt + w));
}

static void on_syn_sent(rs_utcp_t *s, rs_utcp_conn_t *c, const seg_t *g, uint64_t now) {
    bool ack_ok = (g->flags & F_ACK) && g->ack == c->iss + 1u;
    if ((g->flags & F_ACK) && !ack_ok) { s->stats.drop_out_of_window++; return; }
    if (g->flags & F_RST) {
        if (ack_ok) conn_closed(c, RS_UTCP_ERR_REFUSED);
        return;
    }
    if (!(g->flags & F_SYN) || !ack_ok) { s->stats.drop_out_of_window++; return; }  /* no simultaneous open */
    c->irs = g->seq;
    c->rcv_nxt = g->seq + 1u;
    c->rcv_adv = c->rcv_nxt;
    c->snd_una = c->iss + 1u;
    if (SEQ_LT(c->snd_nxt, c->snd_una)) c->snd_nxt = c->snd_una;
    uint32_t peer_mss = g->mss ? g->mss : DEFAULT_PEER_MSS;
    c->mss = (uint16_t)umax(umin(s->mss, peer_mss), 64u);
    if (g->ws >= 0) { c->snd_ws = (uint8_t)g->ws; c->rcv_ws = RS_UTCP_RCV_WS; }
    else { c->snd_ws = 0; c->rcv_ws = 0; }
    c->sack_ok = g->sack_ok;
    c->snd_wnd = g->win;                               /* a SYN's window is never scaled */
    c->snd_wl1 = g->seq;
    c->snd_wl2 = g->ack;
    c->cwnd = c->retries ? c->mss : INIT_CWND_SEGS * (uint32_t)c->mss;
    if (!c->retries) rtt_sample(c, (uint32_t)(now - c->syn_t0));
    else c->rto = RTO_INIT_MS;
    c->retries = 0;
    c->rto_at = 0;
    c->st = RS_UTCP_ST_ESTABLISHED;
    c->ack_now = true;
    rearm(c, now);
}

void rs_utcp_input(rs_utcp_t *s, const uint8_t *pkt, size_t len, uint64_t now) {
    if (!s || !pkt) return;
    s->stats.in_packets++;
    if (len < IP_HDR || (pkt[0] >> 4) != 4) { s->stats.drop_ip++; return; }
    size_t ihl = (size_t)(pkt[0] & 0x0F) * 4u;
    size_t total = rd16(pkt + 2);
    if (ihl < IP_HDR || total < ihl || total > len) { s->stats.drop_ip++; return; }
    if (rs_utcp_csum_fold(sum_bytes(0, pkt, ihl)) != 0xFFFFu) { s->stats.drop_checksum++; return; }
    if (rd16(pkt + 6) & 0x3FFFu) { s->stats.drop_fragment++; return; }   /* MF or an offset */
    if (pkt[9] != 6) { s->stats.drop_not_tcp++; return; }
    uint32_t src = rd32(pkt + 12), dst = rd32(pkt + 16);
    if (dst != s->local_ip) { s->stats.drop_not_ours++; return; }

    const uint8_t *t = pkt + ihl;
    size_t tlen = total - ihl;
    if (tlen < TCP_HDR) { s->stats.drop_tcp_header++; return; }
    size_t doff = (size_t)(t[12] >> 4) * 4u;
    if (doff < TCP_HDR || doff > tlen) { s->stats.drop_tcp_header++; return; }
    if (rs_utcp_csum_fold(sum_bytes(pseudo_sum(src, dst, (uint16_t)tlen), t, tlen)) != 0xFFFFu) {
        s->stats.drop_checksum++;
        return;
    }
    uint16_t sport = rd16(t), dport = rd16(t + 2);
    rs_utcp_conn_t *c = nullptr;
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i) {
        rs_utcp_conn_t *x = &s->c[i];
        if (x->st != RS_UTCP_ST_FREE && x->st != RS_UTCP_ST_CLOSED &&
            x->rip == src && x->rport == sport && x->lport == dport) { c = x; break; }
    }
    if (!c) { s->stats.drop_not_ours++; return; }

    seg_t g = {
        .seq = rd32(t + 4), .ack = rd32(t + 8), .flags = t[13], .win = rd16(t + 14),
        .ws = -1, .data = t + doff, .len = (uint32_t)(tlen - doff),
    };
    if (!parse_options(t + TCP_HDR, doff - TCP_HDR, &g)) { s->stats.drop_tcp_header++; return; }

    if (c->st == RS_UTCP_ST_SYN_SENT) { on_syn_sent(s, c, &g, now); return; }

    uint32_t seg_len = g.len + ((g.flags & F_SYN) ? 1u : 0u) + ((g.flags & F_FIN) ? 1u : 0u);
    if (g.flags & F_RST) {
        if (g.seq == c->rcv_nxt) conn_closed(c, RS_UTCP_ERR_RESET);
        else if (acceptable(c, g.seq, 0)) c->ack_now = true;     /* RFC 5961 challenge ACK */
        else s->stats.drop_out_of_window++;
        return;
    }
    if (!acceptable(c, g.seq, seg_len)) {
        s->stats.drop_out_of_window++;
        c->ack_now = true;
        return;
    }
    if (g.flags & F_SYN) { c->ack_now = true; return; }       /* challenge ACK, RFC 5961 */
    if (!(g.flags & F_ACK)) return;
    c->retries = 0;
    on_ack(s, c, &g, g.len, now);
    if (c->st == RS_UTCP_ST_FREE || c->st == RS_UTCP_ST_CLOSED) return;
    on_data(c, &g, now);
}

/* ---- API ---- */

void rs_utcp_init(rs_utcp_t *s, uint32_t local_ip, uint16_t mtu, uint64_t seed) {
    if (!s) return;
    memset(s, 0, sizeof *s - sizeof s->c);
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i) s->c[i].st = RS_UTCP_ST_FREE;
    if (mtu < RS_UTCP_MIN_MTU) mtu = RS_UTCP_MIN_MTU;
    if (mtu > RS_UTCP_MAX_MTU) mtu = RS_UTCP_MAX_MTU;
    s->local_ip = local_ip;
    s->mtu = mtu;
    s->mss = (uint16_t)(mtu - IP_HDR - TCP_HDR);
    s->rng = seed;
    s->ip_id = (uint16_t)rng_next(s);
}

int rs_utcp_connect(rs_utcp_t *s, uint32_t remote_ip, uint16_t remote_port, uint64_t now) {
    if (!s || remote_port == 0) return -1;
    int id = -1;
    for (int i = 0; i < RS_UTCP_MAX_CONN; ++i)
        if (s->c[i].st == RS_UTCP_ST_FREE) { id = i; break; }
    if (id < 0) {                                       /* reuse the oldest TIME_WAIT (a client may) */
        for (int i = 0; i < RS_UTCP_MAX_CONN; ++i)
            if (s->c[i].st == RS_UTCP_ST_TIME_WAIT && (id < 0 || s->c[i].linger_at < s->c[id].linger_at)) id = i;
        if (id < 0) return -1;
        s->c[id].st = RS_UTCP_ST_FREE;                  /* a new port and ISS below: old segments miss it */
    }
    uint16_t port = 0;
    for (int tries = 0; tries < 64 && port == 0; ++tries) {
        uint16_t p = (uint16_t)(49152u + rng_next(s) % 16384u);
        bool used = false;
        for (int i = 0; i < RS_UTCP_MAX_CONN; ++i)
            if (s->c[i].st != RS_UTCP_ST_FREE && s->c[i].lport == p) used = true;
        if (!used) port = p;
    }
    if (port == 0) return -1;
    rs_utcp_conn_t *c = &s->c[id];
    memset(c, 0, offsetof(rs_utcp_conn_t, snd_buf));
    c->st = RS_UTCP_ST_SYN_SENT;
    c->rip = remote_ip;
    c->rport = remote_port;
    c->lport = port;
    c->iss = (uint32_t)rng_next(s);
    c->snd_una = c->snd_nxt = c->snd_max = c->iss;
    c->snd_base = c->iss + 1u;
    c->mss = s->mss;
    c->rcv_ws = RS_UTCP_RCV_WS;
    c->rto = RTO_INIT_MS;
    c->ssthresh = 0xFFFFFFFFu;
    c->syn_due = true;
    (void)now;
    return id;
}

size_t rs_utcp_write(rs_utcp_t *s, int id, const void *data, size_t len) {
    rs_utcp_conn_t *c = conn_of(s, id);
    if (!c || !data || c->fin_queued) return 0;
    if (c->st != RS_UTCP_ST_ESTABLISHED && c->st != RS_UTCP_ST_CLOSE_WAIT && c->st != RS_UTCP_ST_SYN_SENT) return 0;
    uint32_t room = RS_UTCP_SND_CAP - c->snd_len;
    uint32_t n = (uint32_t)(len < room ? len : room);
    uint32_t off = (c->snd_head + c->snd_len) % RS_UTCP_SND_CAP;
    uint32_t first = umin(n, RS_UTCP_SND_CAP - off);
    memcpy(c->snd_buf + off, data, first);
    if (n > first) memcpy(c->snd_buf, (const uint8_t *)data + first, n - first);
    c->snd_len += n;
    return n;
}

size_t rs_utcp_read(rs_utcp_t *s, int id, void *out, size_t cap, uint64_t now) {
    rs_utcp_conn_t *c = conn_of(s, id);
    if (!c || !out) return 0;
    uint32_t n = (uint32_t)(cap < c->rcv_len ? cap : c->rcv_len);
    if (n == 0) return 0;
    uint32_t first = umin(n, RS_UTCP_RCV_CAP - c->rcv_head);
    memcpy(out, c->rcv_buf + c->rcv_head, first);
    if (n > first) memcpy((uint8_t *)out + first, c->rcv_buf, n - first);
    c->rcv_head = (c->rcv_head + n) % RS_UTCP_RCV_CAP;
    c->rcv_len -= n;
    /* window update when the window opened by enough */
    if (synchronized(c) && !c->peer_fin) {
        uint32_t edge = c->rcv_nxt + rcv_free(c);
        uint32_t grow = edge - c->rcv_adv;
        if (SEQ_GT(edge, c->rcv_adv) && grow >= umin(RS_UTCP_RCV_CAP / 2u, 2u * c->mss)) c->ack_now = true;
    }
    (void)now;
    return n;
}

rs_utcp_status_t rs_utcp_status(const rs_utcp_t *s, int id) {
    rs_utcp_status_t st = { .phase = RS_UTCP_CLOSED };
    if (!s || id < 0 || id >= RS_UTCP_MAX_CONN) return st;
    const rs_utcp_conn_t *c = &s->c[id];
    if (c->st == RS_UTCP_ST_FREE || c->released) return st;
    st.err = (rs_utcp_err_t)c->err;
    st.readable = c->rcv_len;
    if (c->st == RS_UTCP_ST_SYN_SENT) st.phase = RS_UTCP_CONNECTING;
    else if (c->st == RS_UTCP_ST_CLOSED) st.phase = RS_UTCP_CLOSED;
    else st.phase = RS_UTCP_OPEN;
    bool can_write = (c->st == RS_UTCP_ST_ESTABLISHED || c->st == RS_UTCP_ST_CLOSE_WAIT ||
                      c->st == RS_UTCP_ST_SYN_SENT) && !c->fin_queued;
    st.writable = can_write ? RS_UTCP_SND_CAP - c->snd_len : 0;
    st.eof = c->peer_fin && c->rcv_len == 0;
    return st;
}

void rs_utcp_close(rs_utcp_t *s, int id, uint64_t now) {
    rs_utcp_conn_t *c = conn_of(s, id);
    if (!c) return;
    c->released = true;
    if (c->st == RS_UTCP_ST_CLOSED || c->st == RS_UTCP_ST_SYN_SENT) { conn_free(c); return; }
    if (c->rcv_len > 0) { c->rst_pending = true; return; }   /* unread data: abort, as TCP stacks do */
    switch (c->st) {
    case RS_UTCP_ST_ESTABLISHED: c->fin_queued = true; c->st = RS_UTCP_ST_FIN_WAIT_1; break;
    case RS_UTCP_ST_CLOSE_WAIT:  c->fin_queued = true; c->st = RS_UTCP_ST_LAST_ACK; break;
    case RS_UTCP_ST_FIN_WAIT_2:  c->linger_at = now + FIN_WAIT2_MS; break;
    default: break;
    }
}

void rs_utcp_abort(rs_utcp_t *s, int id) {
    rs_utcp_conn_t *c = conn_of(s, id);
    if (!c) return;
    c->released = true;
    if (synchronized(c)) c->rst_pending = true;
    else conn_free(c);
}
