/* SPDX-License-Identifier: MIT */
/* Test-only: lets the Python live test allocate rs_utcp_t through ctypes. */
#include "rs_utcp.h"

size_t rs_utcp_shim_sizeof(void) { return sizeof(rs_utcp_t); }
const rs_utcp_stats_t *rs_utcp_shim_stats(const rs_utcp_t *s) { return &s->stats; }

/* Test-only snapshot of one connection's sequence state, for diagnosing stalls. */
void rs_utcp_shim_conn(const rs_utcp_t *s, int id, uint64_t out[26]) {
    const rs_utcp_conn_t *c = &s->c[id];
    const uint64_t v[24] = {
        c->st, c->snd_una - c->iss, c->snd_nxt - c->iss, c->snd_max - c->iss, c->snd_base - c->iss,
        c->snd_len, c->snd_wnd, c->cwnd, c->ssthresh, c->in_recovery, c->dupacks, c->retries,
        c->rto, c->rto_at, c->persist_at, c->delack_at, c->rcv_nxt - c->irs, c->rcv_len, c->ooo_n,
        c->rexmit_one, c->persist_fire, c->ack_now, c->recover - c->iss, c->fin_queued,
    };
    for (int i = 0; i < 24; ++i) out[i] = v[i];
    out[24] = c->irs;
    out[25] = c->iss;
}
