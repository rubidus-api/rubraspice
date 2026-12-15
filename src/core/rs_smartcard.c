/* SPDX-License-Identifier: MIT */
#include "rs_smartcard.h"

#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

proven_err_t rs_vsc_encode(
    rs_vsc_msg_type_t type,
    uint32_t reader_id,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > RS_VSC_MAX_PAYLOAD) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (payload.size > 0u && payload.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = RS_VSC_HDR_BYTES + payload.size;
    if (cap < need) return PROVEN_ERR_OUT_OF_BOUNDS;

    rs_put_u32_le(out + 0u, (uint32_t)type);
    rs_put_u32_le(out + 4u, reader_id);
    rs_put_u32_le(out + 8u, (uint32_t)payload.size);
    if (payload.size > 0u && payload.ptr != out + RS_VSC_HDR_BYTES) {
        memmove(out + RS_VSC_HDR_BYTES, payload.ptr, payload.size);
    }
    *out_len = need;
    return PROVEN_OK;
}

proven_err_t rs_vsc_parse(
    proven_mem_view_t msg,
    uint32_t *out_type,
    uint32_t *out_reader_id,
    proven_mem_view_t *out_payload) {
    if (out_type == nullptr || out_reader_id == nullptr || out_payload == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (msg.ptr == nullptr || msg.size < RS_VSC_HDR_BYTES) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t type = rs_get_u32_le(msg.ptr + 0u);
    uint32_t rid = rs_get_u32_le(msg.ptr + 4u);
    uint32_t len = rs_get_u32_le(msg.ptr + 8u);
    if ((size_t)len > RS_VSC_MAX_PAYLOAD || (size_t)len > msg.size - RS_VSC_HDR_BYTES) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    *out_type = type;
    *out_reader_id = rid;
    out_payload->ptr = (len > 0u) ? (msg.ptr + RS_VSC_HDR_BYTES) : nullptr;
    out_payload->size = (size_t)len;
    return PROVEN_OK;
}

proven_err_t rs_vsc_encode_reader_add(
    const char *reader_name,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (reader_name == nullptr || reader_name[0] == '\0') return PROVEN_ERR_INVALID_ARG;
    char tmp[RS_SCARD_READER_CAP];
    size_t nlen = strlen(reader_name);
    if (nlen >= RS_SCARD_READER_CAP) nlen = RS_SCARD_READER_CAP - 1u;
    if (nlen > 0u) memcpy(tmp, reader_name, nlen);
    tmp[nlen] = '\0';
    return rs_vsc_encode(
        RS_VSC_READER_ADD, RS_VSC_UNDEFINED_READER_ID,
        (proven_mem_view_t){ .ptr = (const uint8_t *)tmp, .size = nlen + 1u },
        out, cap, out_len);
}

proven_err_t rs_vsc_encode_reader_remove(
    uint32_t reader_id,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    return rs_vsc_encode(
        RS_VSC_READER_REMOVE, reader_id,
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
        out, cap, out_len);
}

proven_err_t rs_vsc_encode_atr(
    uint32_t reader_id,
    proven_mem_view_t atr,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    return rs_vsc_encode(RS_VSC_ATR, reader_id, atr, out, cap, out_len);
}

proven_err_t rs_vsc_encode_card_remove(
    uint32_t reader_id,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    return rs_vsc_encode(
        RS_VSC_CARD_REMOVE, reader_id,
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
        out, cap, out_len);
}

proven_err_t rs_vsc_encode_apdu(
    uint32_t reader_id,
    proven_mem_view_t apdu,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    return rs_vsc_encode(RS_VSC_APDU, reader_id, apdu, out, cap, out_len);
}

proven_err_t rs_vsc_encode_error(
    uint32_t reader_id,
    uint32_t code,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    uint8_t buf[4];
    rs_put_u32_le(buf, code);
    return rs_vsc_encode(
        RS_VSC_ERROR, reader_id,
        (proven_mem_view_t){ .ptr = buf, .size = 4u },
        out, cap, out_len);
}

static void rs_scard_norm_name(const char *src, char dst[RS_SCARD_READER_CAP]) {
    snprintf(dst, RS_SCARD_READER_CAP, "%s", src);
}

void rs_scard_state_init(rs_scard_state_t *st) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
}

proven_err_t rs_scard_register_pending(
    rs_scard_state_t *st,
    const char *name,
    size_t *out_slot) {
    if (st == nullptr || name == nullptr || name[0] == '\0' || out_slot == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    char norm[RS_SCARD_READER_CAP];
    rs_scard_norm_name(name, norm);
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (st->readers[i].in_use && strcmp(st->readers[i].name, norm) == 0) {
            *out_slot = i;
            return PROVEN_ERR_EXISTS;
        }
    }
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (!st->readers[i].in_use) {
            memset(&st->readers[i], 0, sizeof(st->readers[i]));
            st->readers[i].in_use = true;
            st->readers[i].pending_add = true;
            st->readers[i].reader_id = RS_VSC_UNDEFINED_READER_ID;
            st->readers[i].pending_seq = ++st->next_seq;
            memcpy(st->readers[i].name, norm, sizeof(norm));
            *out_slot = i;
            return PROVEN_OK;
        }
    }
    return PROVEN_ERR_OUT_OF_BOUNDS;
}

proven_err_t rs_scard_on_vsc_error(
    rs_scard_state_t *st,
    uint32_t reader_id,
    uint32_t code,
    size_t *out_bound_slot) {
    if (out_bound_slot != nullptr) *out_bound_slot = SIZE_MAX;
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;

    size_t best = SIZE_MAX;
    uint64_t best_seq = UINT64_MAX;
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (st->readers[i].in_use && st->readers[i].pending_add &&
            st->readers[i].pending_seq < best_seq) {
            best_seq = st->readers[i].pending_seq;
            best = i;
        }
    }
    if (best < RS_SCARD_MAX_READERS) {
        st->readers[best].pending_add = false;
        if (code == RS_VSC_ERR_SUCCESS) {
            st->readers[best].bound = true;
            st->readers[best].reader_id = reader_id;
            if (out_bound_slot != nullptr) *out_bound_slot = best;
            return PROVEN_OK;
        }
        rs_scard_remove_slot(st, best);
        return PROVEN_ERR_INVALID_STATE;
    }
    return (code == RS_VSC_ERR_SUCCESS) ? PROVEN_OK : PROVEN_ERR_INVALID_STATE;
}

int rs_scard_find_by_id(const rs_scard_state_t *st, uint32_t reader_id) {
    if (st == nullptr || reader_id == RS_VSC_UNDEFINED_READER_ID) return -1;
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (st->readers[i].in_use && st->readers[i].bound &&
            st->readers[i].reader_id == reader_id) {
            return (int)i;
        }
    }
    return -1;
}

int rs_scard_find_by_name(const rs_scard_state_t *st, const char *name) {
    if (st == nullptr || name == nullptr || name[0] == '\0') return -1;
    char norm[RS_SCARD_READER_CAP];
    rs_scard_norm_name(name, norm);
    for (size_t i = 0u; i < RS_SCARD_MAX_READERS; ++i) {
        if (st->readers[i].in_use && strcmp(st->readers[i].name, norm) == 0) {
            return (int)i;
        }
    }
    return -1;
}

void rs_scard_set_card(
    rs_scard_state_t *st,
    size_t slot,
    bool present,
    const uint8_t *atr,
    size_t atr_len) {
    if (st == nullptr || slot >= RS_SCARD_MAX_READERS || !st->readers[slot].in_use) return;
    st->readers[slot].card_present = present;
    if (present && atr != nullptr && atr_len > 0u) {
        if (atr_len > RS_SCARD_ATR_MAX_BYTES) atr_len = RS_SCARD_ATR_MAX_BYTES;
        memcpy(st->readers[slot].atr, atr, atr_len);
        st->readers[slot].atr_len = atr_len;
    } else {
        memset(st->readers[slot].atr, 0, sizeof(st->readers[slot].atr));
        st->readers[slot].atr_len = 0u;
    }
}

void rs_scard_remove_slot(rs_scard_state_t *st, size_t slot) {
    if (st == nullptr || slot >= RS_SCARD_MAX_READERS) return;
    memset(&st->readers[slot], 0, sizeof(st->readers[slot]));
}
