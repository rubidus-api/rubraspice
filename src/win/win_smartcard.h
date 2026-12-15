/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SMARTCARD_H
#define RUBRASPICE_WIN_SMARTCARD_H

#ifdef _WIN32

#include "proven/error.h"
#include "proven/types.h"
#include "rs_smartcard.h"
#include "rs_spice_conn.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct rs_win_scard_ctx rs_win_scard_ctx_t;

bool rs_win_scard_create(rs_win_scard_ctx_t **out_ctx);
void rs_win_scard_destroy(rs_win_scard_ctx_t *ctx);

[[nodiscard]] proven_err_t rs_win_scard_sync_readers(
    rs_win_scard_ctx_t *ctx,
    rs_spice_channel_t *ch,
    uint32_t *out_reader_count);

proven_err_t rs_win_scard_handle_msg(
    rs_win_scard_ctx_t *ctx,
    rs_spice_channel_t *ch,
    proven_mem_view_t body);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SMARTCARD_H */
