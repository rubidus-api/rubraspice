/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SPICE_CONN_INTERNAL_H
#define RUBRASPICE_SPICE_CONN_INTERNAL_H

#include "rs_spice_conn.h"

void rs_spice_channel_reset_fields(rs_spice_channel_t *ch, bool init_atomics);

void rs_diag_fail(
    rs_spice_diag_t *diag,
    rs_spice_stage_t stage,
    proven_err_t err,
    rs_spice_link_err_t lerr);

#endif /* RUBRASPICE_SPICE_CONN_INTERNAL_H */
