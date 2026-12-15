/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SMARTCARD_H
#define RUBRASPICE_SMARTCARD_H

#include "proven/error.h"
#include "proven/memory.h"
#include "proven/types.h"
#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_VSC_HDR_BYTES       = 12u,
    RS_VSC_MAX_PAYLOAD     = 65540u,
    RS_SCARD_MAX_READERS   = 4u,
    RS_SCARD_READER_CAP    = 128u,
    RS_SCARD_ATR_MAX_BYTES = 64u,
};

[[nodiscard]] proven_err_t rs_vsc_encode(
    rs_vsc_msg_type_t type,
    uint32_t reader_id,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_parse(
    proven_mem_view_t msg,
    uint32_t *out_type,
    uint32_t *out_reader_id,
    proven_mem_view_t *out_payload);

[[nodiscard]] proven_err_t rs_vsc_encode_reader_add(
    const char *reader_name,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_encode_reader_remove(
    uint32_t reader_id,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_encode_atr(
    uint32_t reader_id,
    proven_mem_view_t atr,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_encode_card_remove(
    uint32_t reader_id,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_encode_apdu(
    uint32_t reader_id,
    proven_mem_view_t apdu,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_vsc_encode_error(
    uint32_t reader_id,
    uint32_t code,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

typedef struct {
    bool     in_use;
    bool     pending_add;
    bool     bound;
    uint32_t reader_id;
    uint64_t pending_seq;
    char     name[RS_SCARD_READER_CAP];
    bool     card_present;
    uint8_t  atr[RS_SCARD_ATR_MAX_BYTES];
    size_t   atr_len;
} rs_scard_reader_t;

typedef struct {
    rs_scard_reader_t readers[RS_SCARD_MAX_READERS];
    uint64_t          next_seq;
} rs_scard_state_t;

void rs_scard_state_init(rs_scard_state_t *st);

[[nodiscard]] proven_err_t rs_scard_register_pending(
    rs_scard_state_t *st,
    const char *name,
    size_t *out_slot);

[[nodiscard]] proven_err_t rs_scard_on_vsc_error(
    rs_scard_state_t *st,
    uint32_t reader_id,
    uint32_t code,
    size_t *out_bound_slot);

int rs_scard_find_by_id(const rs_scard_state_t *st, uint32_t reader_id);
int rs_scard_find_by_name(const rs_scard_state_t *st, const char *name);

void rs_scard_set_card(
    rs_scard_state_t *st,
    size_t slot,
    bool present,
    const uint8_t *atr,
    size_t atr_len);

void rs_scard_remove_slot(rs_scard_state_t *st, size_t slot);

#endif /* RUBRASPICE_SMARTCARD_H */
