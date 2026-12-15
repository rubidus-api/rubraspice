/* SPDX-License-Identifier: MIT */
#include "rs_spice_conn.h"

#include <stdio.h>
#include <string.h>

void rs_bw_meter_init(rs_bw_meter_t *m) {
    if (m == nullptr) return;
    memset(m, 0, sizeof(*m));
}

static uint64_t rs_bw_rate_saturating(uint64_t delta, uint64_t dt_ms) {
    if (dt_ms == 0u) return UINT64_MAX;
    if (delta <= UINT64_MAX / 1000u) {
        return (delta * 1000u) / dt_ms;
    }
    uint64_t q = delta / dt_ms;
    if (q > UINT64_MAX / 1000u) return UINT64_MAX;
    return q * 1000u;
}

void rs_bw_meter_sample(
    rs_bw_meter_t *m,
    uint64_t now_ms,
    uint64_t total_rx,
    uint64_t total_tx,
    uint64_t *out_rx_bps,
    uint64_t *out_tx_bps) {
    if (m == nullptr) {
        if (out_rx_bps != nullptr) *out_rx_bps = 0u;
        if (out_tx_bps != nullptr) *out_tx_bps = 0u;
        return;
    }
    if (!m->initialized || now_ms < m->last_ms) {
        m->initialized = true;
        m->last_ms = now_ms;
        m->last_rx = total_rx;
        m->last_tx = total_tx;
        m->rx_bps = 0u;
        m->tx_bps = 0u;
    } else {
        uint64_t dt_ms = now_ms - m->last_ms;
        if (dt_ms >= 200u) {
            uint64_t drx = (total_rx >= m->last_rx) ? (total_rx - m->last_rx) : 0u;
            uint64_t dtx = (total_tx >= m->last_tx) ? (total_tx - m->last_tx) : 0u;
            m->rx_bps = rs_bw_rate_saturating(drx, dt_ms);
            m->tx_bps = rs_bw_rate_saturating(dtx, dt_ms);
            m->last_ms = now_ms;
            m->last_rx = total_rx;
            m->last_tx = total_tx;
        }
    }
    if (out_rx_bps != nullptr) *out_rx_bps = m->rx_bps;
    if (out_tx_bps != nullptr) *out_tx_bps = m->tx_bps;
}

void rs_format_bytes(uint64_t bytes, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return;
    if (bytes < 1024u) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024u * 1024u) {
        snprintf(out, cap, "%.1f KiB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        snprintf(out, cap, "%.2f MiB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, cap, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
    out[cap - 1u] = '\0';
}

void rs_format_rate(uint64_t bps, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return;
    if (bps < 1024u) {
        snprintf(out, cap, "%llu B/s", (unsigned long long)bps);
    } else if (bps < 1024u * 1024u) {
        snprintf(out, cap, "%.1f KiB/s", (double)bps / 1024.0);
    } else {
        snprintf(out, cap, "%.2f MiB/s", (double)bps / (1024.0 * 1024.0));
    }
    out[cap - 1u] = '\0';
}
