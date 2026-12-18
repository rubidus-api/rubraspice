/* SPDX-License-Identifier: MIT */
/* A test peer's own IPv4/TCP packet code, independent of rs_utcp's (tests only). */
#ifndef TEST_TCP_PKT_H
#define TEST_TCP_PKT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

static inline uint32_t t_sum(uint32_t sum, const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 1 < n; i += 2) sum += (uint32_t)(p[i] << 8 | p[i + 1]);
    if (n & 1u) sum += (uint32_t)p[n - 1] << 8;
    return sum;
}
static inline uint16_t t_fold(uint32_t s) { while (s >> 16) s = (s & 0xFFFF) + (s >> 16); return (uint16_t)s; }
static inline void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void p32(uint8_t *p, uint32_t v) { p16(p, v >> 16); p16(p + 2, v); }
static inline uint32_t g16(const uint8_t *p) { return (uint32_t)(p[0] << 8 | p[1]); }
static inline uint32_t g32(const uint8_t *p) { return g16(p) << 16 | g16(p + 2); }

typedef struct {
    uint16_t sport, dport;
    uint32_t src, dst, seq, ack;
    uint8_t flags;
    uint16_t win;
    int mss, ws;
    bool sack_ok;
    int nsack;
    uint32_t sack_s[4], sack_e[4];
    const uint8_t *data;
    size_t len;
    bool ip_ok, tcp_ok, df;
} pkt_t;

static inline size_t mk(uint8_t *b, uint32_t src, uint32_t dst, uint16_t sport, uint16_t dport, uint8_t flags,
                 uint32_t seq, uint32_t ack, uint16_t win, const void *data, size_t n, int syn_opts) {
    /* syn_opts: 0 none; 1 MSS 1460 + window scale 7; 2 the same + SACK-permitted */
    size_t opt = syn_opts == 2 ? 12 : syn_opts ? 8 : 0, tl = 20 + opt + n;
    memset(b, 0, 40 + opt);
    b[0] = 0x45; p16(b + 2, (uint32_t)(20 + tl)); b[8] = 64; b[9] = 6;
    p32(b + 12, src); p32(b + 16, dst);
    p16(b + 10, (uint16_t)~t_fold(t_sum(0, b, 20)));
    uint8_t *t = b + 20;
    p16(t, sport); p16(t + 2, dport); p32(t + 4, seq); p32(t + 8, ack);
    t[12] = (uint8_t)(((20 + opt) / 4) << 4); t[13] = flags; p16(t + 14, win);
    if (syn_opts) { t[20] = 2; t[21] = 4; p16(t + 22, 1460); t[24] = 1; t[25] = 3; t[26] = 3; t[27] = 7; }
    if (syn_opts == 2) { t[28] = 1; t[29] = 1; t[30] = 4; t[31] = 2; }
    if (n) memcpy(t + 20 + opt, data, n);
    uint32_t ps = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + 6 + (uint32_t)tl;
    p16(t + 16, (uint16_t)~t_fold(t_sum(ps, t, tl)));
    return 20 + tl;
}

static inline pkt_t parse(const uint8_t *b, size_t n) {
    pkt_t k = { .mss = -1, .ws = -1 };
    if (n < 40) return k;
    k.ip_ok = b[0] == 0x45 && g16(b + 2) == n && t_fold(t_sum(0, b, 20)) == 0xFFFF && b[9] == 6;
    k.df = (g16(b + 6) & 0x4000) != 0;
    k.src = g32(b + 12); k.dst = g32(b + 16);
    const uint8_t *t = b + 20;
    size_t tl = n - 20, doff = (size_t)(t[12] >> 4) * 4;
    uint32_t ps = (k.src >> 16) + (k.src & 0xFFFF) + (k.dst >> 16) + (k.dst & 0xFFFF) + 6 + (uint32_t)tl;
    k.tcp_ok = doff >= 20 && doff <= tl && t_fold(t_sum(ps, t, tl)) == 0xFFFF;
    k.sport = (uint16_t)g16(t); k.dport = (uint16_t)g16(t + 2);
    k.seq = g32(t + 4); k.ack = g32(t + 8); k.flags = t[13]; k.win = (uint16_t)g16(t + 14);
    for (size_t i = 20; i < doff;) {
        if (t[i] == 0) break;
        if (t[i] == 1) { i++; continue; }
        if (t[i] == 2) k.mss = (int)g16(t + i + 2);
        if (t[i] == 3) k.ws = t[i + 2];
        if (t[i] == 4 && t[i + 1] == 2) k.sack_ok = true;
        if (t[i] == 5 && t[i + 1] >= 10)
            for (int j = 0; j < (t[i + 1] - 2) / 8 && j < 4; ++j, ++k.nsack) {
                k.sack_s[j] = g32(t + i + 2 + 8 * j);
                k.sack_e[j] = g32(t + i + 6 + 8 * j);
            }
        i += t[i + 1] ? t[i + 1] : 1;
    }
    k.data = t + doff; k.len = tl - doff;
    return k;
}

#endif /* TEST_TCP_PKT_H */
