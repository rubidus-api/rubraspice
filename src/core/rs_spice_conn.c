/* SPDX-License-Identifier: MIT */
#include "rs_spice_conn.h"

#include "rs_rsa_oaep.h"
#include "rs_wire.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static void rs_spice_channel_reset_fields(rs_spice_channel_t *ch, bool init_atomics) {
    if (ch == nullptr) return;
    ch->tcp = (proven_net_conn_t){ 0 };
    ch->transport = (proven_transport_t){ 0 };
    ch->tls_store = nullptr;
    ch->tls_config = nullptr;
    ch->owns_transport = false;
    ch->mini_header = false;
    ch->tx_serial = 0u;
    ch->ack_window = 0u;
    ch->ack_count = 0u;
    ch->ack_generation = 0u;
    ch->common_caps = 0u;
    ch->channel_caps = 0u;
    ch->connection_id = 0u;
    ch->channel_type = 0u;
    ch->channel_id = 0u;
    ch->max_msg_bytes = 0u;
    if (init_atomics) {
        atomic_init(&ch->rx_bytes, 0u);
        atomic_init(&ch->tx_bytes, 0u);
        atomic_init(&ch->rx_msgs, 0u);
        atomic_init(&ch->tx_msgs, 0u);
    } else {
        atomic_store_explicit(&ch->rx_bytes, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->tx_bytes, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->rx_msgs, 0u, memory_order_relaxed);
        atomic_store_explicit(&ch->tx_msgs, 0u, memory_order_relaxed);
    }
}

static void rs_diag_fail(
    rs_spice_diag_t *diag,
    rs_spice_stage_t stage,
    proven_err_t err,
    rs_spice_link_err_t lerr) {
    if (diag == nullptr) return;
    diag->stage = stage;
    diag->err = err;
    diag->link_err = lerr;
}

proven_err_t rs_read_exact(
    proven_transport_t t,
    uint8_t *dst,
    size_t len,
    proven_net_deadline_t until) {
    if (!proven_transport_is_valid(t)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return PROVEN_OK;
    }
    if (dst == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t got = 0;
    while (got < len) {
        proven_result_size_t r = proven_transport_read(
            t,
            (proven_mem_mut_t){ .ptr = dst + got, .size = len - got },
            until);
        if (!proven_is_ok(r.err)) {
            return r.err;
        }
        if (r.value == 0) {
            return PROVEN_ERR_EOF;
        }
        got += r.value;
    }
    return PROVEN_OK;
}

proven_err_t rs_write_all(
    proven_transport_t t,
    const uint8_t *src,
    size_t len,
    proven_net_deadline_t until) {
    if (!proven_transport_is_valid(t)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return PROVEN_OK;
    }
    if (src == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_result_size_t w = proven_transport_write_all(
        t,
        (proven_mem_view_t){ .ptr = src, .size = len },
        until);
    return w.err;
}

proven_err_t rs_spice_link_encode_mess(
    uint32_t connection_id,
    uint8_t channel_type,
    uint8_t channel_id,
    uint32_t common_caps,
    const uint32_t *channel_caps,
    uint32_t num_channel_caps,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (num_channel_caps > 0 && channel_caps == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (num_channel_caps > 16u) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    size_t caps_bytes = (size_t)(1u + num_channel_caps) * 4u;
    size_t body_size = RS_SPICE_LINK_MESS_BODY_SIZE + caps_bytes;
    size_t total_len = RS_SPICE_LINK_HEADER_SIZE + body_size;
    if (out_cap < total_len) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    rs_put_u32_le(out + 0, RS_SPICE_MAGIC);
    rs_put_u32_le(out + 4, RS_SPICE_VERSION_MAJOR);
    rs_put_u32_le(out + 8, RS_SPICE_VERSION_MINOR);
    rs_put_u32_le(out + 12, (uint32_t)body_size);

    uint8_t *b = out + RS_SPICE_LINK_HEADER_SIZE;
    rs_put_u32_le(b + 0, connection_id);
    b[4] = channel_type;
    b[5] = channel_id;
    rs_put_u32_le(b + 6, 1u); /* num_common_caps */
    rs_put_u32_le(b + 10, num_channel_caps);
    rs_put_u32_le(b + 14, RS_SPICE_LINK_MESS_BODY_SIZE);

    uint8_t *c = b + RS_SPICE_LINK_MESS_BODY_SIZE;
    rs_put_u32_le(c, common_caps);
    for (uint32_t i = 0; i < num_channel_caps; ++i) {
        rs_put_u32_le(c + 4u + (size_t)i * 4u, channel_caps[i]);
    }

    *out_len = total_len;
    return PROVEN_OK;
}

proven_err_t rs_spice_link_decode_reply(
    proven_mem_view_t frame,
    rs_spice_link_reply_t *out) {
    if (frame.ptr == nullptr || out == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (frame.size < RS_SPICE_LINK_HEADER_SIZE + RS_SPICE_LINK_REPLY_MIN_BODY) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *p = frame.ptr;
    uint32_t magic = rs_get_u32_le(p + 0);
    uint32_t major = rs_get_u32_le(p + 4);
    uint32_t minor = rs_get_u32_le(p + 8);
    uint32_t size = rs_get_u32_le(p + 12);

    if (magic != RS_SPICE_MAGIC) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (major != RS_SPICE_VERSION_MAJOR || minor != RS_SPICE_VERSION_MINOR) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (size < RS_SPICE_LINK_REPLY_MIN_BODY || size > RS_SPICE_MAX_LINK_SIZE) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (frame.size != (size_t)RS_SPICE_LINK_HEADER_SIZE + (size_t)size) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    const uint8_t *b = p + RS_SPICE_LINK_HEADER_SIZE;
    uint32_t err_code = rs_get_u32_le(b + 0);
    uint32_t num_common = rs_get_u32_le(b + 4 + RS_SPICE_TICKET_PUBKEY_BYTES);
    uint32_t num_chan = rs_get_u32_le(b + 8 + RS_SPICE_TICKET_PUBKEY_BYTES);
    uint32_t caps_offset = rs_get_u32_le(b + 12 + RS_SPICE_TICKET_PUBKEY_BYTES);

    if (caps_offset < RS_SPICE_LINK_REPLY_MIN_BODY || caps_offset > size) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    size_t total_caps = 0;
    if (PROVEN_CKD_ADD(&total_caps, (size_t)num_common, (size_t)num_chan)) {
        return PROVEN_ERR_OVERFLOW;
    }
    size_t caps_bytes = 0;
    if (PROVEN_CKD_MUL(&caps_bytes, total_caps, 4u)) {
        return PROVEN_ERR_OVERFLOW;
    }
    size_t end_off = 0;
    if (PROVEN_CKD_ADD(&end_off, (size_t)caps_offset, caps_bytes) || end_off > (size_t)size) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    memset(out, 0, sizeof(*out));
    out->error = err_code;
    memcpy(out->pub_key, b + 4, RS_SPICE_TICKET_PUBKEY_BYTES);
    out->num_common_caps = num_common;
    out->num_channel_caps = num_chan;

    const uint8_t *caps = b + caps_offset;
    if (num_common > 0) {
        out->common_caps = rs_get_u32_le(caps);
    }
    if (num_chan > 0) {
        out->channel_caps = rs_get_u32_le(caps + (size_t)num_common * 4u);
    }
    return PROVEN_OK;
}

static proven_err_t rs_spice_channel_handshake_internal(
    proven_transport_t t,
    const rs_spice_handshake_opts_t *opts,
    proven_net_deadline_t until,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err) {
    if (out_link_err != nullptr) {
        *out_link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    rs_spice_diag_t *diag = (opts != nullptr) ? opts->diag : nullptr;
    if (diag != nullptr && diag->channel_type == 0u) {
        diag->channel_type = opts->channel_type;
    }
    if (!proven_transport_is_valid(t) || opts == nullptr || out == nullptr) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if (opts->password.size > RS_SPICE_MAX_PASSWORD_LEN) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if (opts->password.size > 0 && opts->password.ptr == nullptr) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }

    out->mini_header = false;
    out->tx_serial = 0;
    out->ack_window = 0;
    out->ack_count = 0;
    out->ack_generation = 0;
    out->common_caps = 0;
    out->channel_caps = 0;
    out->connection_id = opts->connection_id;
    out->channel_type = opts->channel_type;
    out->channel_id = opts->channel_id;
    out->max_msg_bytes = opts->max_msg_bytes > 0
        ? opts->max_msg_bytes
        : RS_SPICE_DEFAULT_MAX_MSG_BYTES;

    uint32_t req_common_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION)
                             | (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE)
                             | (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);
    uint32_t ch_caps[1] = { opts->channel_caps };
    uint32_t num_ch_caps = opts->channel_caps != 0u ? 1u : 0u;

    uint8_t mess_buf[64];
    size_t mess_len = 0;
    proven_err_t err = rs_spice_link_encode_mess(
        opts->connection_id,
        opts->channel_type,
        opts->channel_id,
        req_common_caps,
        ch_caps,
        num_ch_caps,
        mess_buf,
        sizeof(mess_buf),
        &mess_len);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_SEND, err, RS_SPICE_LINK_ERR_ERROR);
        return err;
    }

    err = rs_write_all(t, mess_buf, mess_len, until);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_SEND, err, RS_SPICE_LINK_ERR_ERROR);
        return err;
    }

    uint8_t reply_buf[RS_SPICE_LINK_HEADER_SIZE + RS_SPICE_MAX_LINK_SIZE];
    err = rs_read_exact(t, reply_buf, RS_SPICE_LINK_HEADER_SIZE, until);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_HEADER, err, RS_SPICE_LINK_ERR_ERROR);
        return err;
    }

    uint32_t magic = rs_get_u32_le(reply_buf + 0);
    uint32_t major = rs_get_u32_le(reply_buf + 4);
    uint32_t minor = rs_get_u32_le(reply_buf + 8);
    uint32_t size = rs_get_u32_le(reply_buf + 12);
    if (diag != nullptr) {
        diag->have_peer_header = true;
        memcpy(diag->peer_magic, reply_buf, 4u);
        diag->peer_major = major;
        diag->peer_minor = minor;
        diag->peer_body_size = size;
    }
    if (magic != RS_SPICE_MAGIC) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_HEADER, PROVEN_ERR_PROTOCOL, RS_SPICE_LINK_ERR_INVALID_MAGIC);
        return PROVEN_ERR_PROTOCOL;
    }
    if (major != RS_SPICE_VERSION_MAJOR || minor != RS_SPICE_VERSION_MINOR) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_HEADER, PROVEN_ERR_UNSUPPORTED, RS_SPICE_LINK_ERR_VERSION_MISMATCH);
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (size < RS_SPICE_LINK_REPLY_MIN_BODY || size > RS_SPICE_MAX_LINK_SIZE) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_HEADER, PROVEN_ERR_PROTOCOL, RS_SPICE_LINK_ERR_INVALID_DATA);
        return PROVEN_ERR_PROTOCOL;
    }

    err = rs_read_exact(t, reply_buf + RS_SPICE_LINK_HEADER_SIZE, size, until);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_BODY, err, RS_SPICE_LINK_ERR_ERROR);
        return err;
    }

    rs_spice_link_reply_t reply;
    err = rs_spice_link_decode_reply(
        (proven_mem_view_t){
            .ptr = reply_buf,
            .size = (size_t)RS_SPICE_LINK_HEADER_SIZE + (size_t)size,
        },
        &reply);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_REPLY, PROVEN_ERR_PROTOCOL, RS_SPICE_LINK_ERR_INVALID_DATA);
        return PROVEN_ERR_PROTOCOL;
    }

    if (out_link_err != nullptr) {
        *out_link_err = (rs_spice_link_err_t)reply.error;
    }
    if (reply.error != RS_SPICE_LINK_ERR_OK) {
        rs_diag_fail(diag, RS_SPICE_STAGE_LINK_REPLY, PROVEN_ERR_PERMISSION, (rs_spice_link_err_t)reply.error);
        return PROVEN_ERR_PERMISSION;
    }

    /* Send SpiceLinkAuthMechanism if server supports AUTH_SELECTION */
    if ((reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION)) != 0u) {
        if ((reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE)) == 0u) {
            if (diag != nullptr) {
                diag->peer_common_caps = reply.common_caps;
            }
            rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_MECH, PROVEN_ERR_UNSUPPORTED, RS_SPICE_LINK_ERR_OK);
            return PROVEN_ERR_UNSUPPORTED;
        }
        uint8_t mech[4];
        rs_put_u32_le(mech, RS_SPICE_COMMON_CAP_AUTH_SPICE);
        err = rs_write_all(t, mech, sizeof(mech), until);
        if (!proven_is_ok(err)) {
            rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_MECH, err, RS_SPICE_LINK_ERR_OK);
            return err;
        }
    }

    /* Encrypt NUL-terminated password with server's 1024-bit RSA public key */
    uint8_t pw_plain[RS_SPICE_MAX_PASSWORD_LEN + 1u];
    memset(pw_plain, 0, sizeof(pw_plain));
    if (opts->password.size > 0) {
        memcpy(pw_plain, opts->password.ptr, opts->password.size);
    }
    size_t pw_plain_len = opts->password.size + 1u;

    uint8_t cipher[RS_SPICE_TICKET_CIPHER_BYTES];
    err = rs_rsa1024_oaep_sha1_encrypt(
        (proven_mem_view_t){ .ptr = reply.pub_key, .size = RS_SPICE_TICKET_PUBKEY_BYTES },
        (proven_mem_view_t){ .ptr = pw_plain, .size = pw_plain_len },
        cipher);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = pw_plain, .size = sizeof(pw_plain) });
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_ENCRYPT, err, RS_SPICE_LINK_ERR_OK);
        return err;
    }

    err = rs_write_all(t, cipher, sizeof(cipher), until);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = cipher, .size = sizeof(cipher) });
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_SEND, err, RS_SPICE_LINK_ERR_OK);
        return err;
    }

    uint8_t auth_res_buf[4];
    err = rs_read_exact(t, auth_res_buf, sizeof(auth_res_buf), until);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_RESULT, err, RS_SPICE_LINK_ERR_OK);
        return err;
    }
    uint32_t auth_res = rs_get_u32_le(auth_res_buf);
    if (out_link_err != nullptr) {
        *out_link_err = (rs_spice_link_err_t)auth_res;
    }
    if (auth_res != RS_SPICE_LINK_ERR_OK) {
        rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_RESULT, PROVEN_ERR_PERMISSION, (rs_spice_link_err_t)auth_res);
        return PROVEN_ERR_PERMISSION;
    }

    out->common_caps = reply.common_caps;
    out->channel_caps = reply.channel_caps;
    out->mini_header = (reply.common_caps & (1u << RS_SPICE_COMMON_CAP_MINI_HEADER)) != 0u;
    if (diag != nullptr) {
        diag->stage = RS_SPICE_STAGE_NONE;
        diag->err = PROVEN_OK;
        diag->link_err = RS_SPICE_LINK_ERR_OK;
    }
    return PROVEN_OK;
}

proven_err_t rs_spice_channel_handshake_transport(
    proven_transport_t t,
    const rs_spice_handshake_opts_t *opts,
    proven_net_deadline_t until,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err) {
    if (out_link_err != nullptr) {
        *out_link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (out != nullptr) {
        rs_spice_channel_reset_fields(out, true);
    }
    rs_spice_diag_t *diag = (opts != nullptr) ? opts->diag : nullptr;
    if (!proven_transport_is_valid(t) || opts == nullptr || out == nullptr) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    out->transport = t;
    out->owns_transport = false;
    return rs_spice_channel_handshake_internal(t, opts, until, out, out_link_err);
}

proven_err_t rs_spice_channel_connect(
    proven_allocator_t alloc,
    const rs_spice_connect_options_t *opts,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err) {
    if (out_link_err != nullptr) {
        *out_link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (out != nullptr) {
        rs_spice_channel_reset_fields(out, true);
    }
    rs_spice_diag_t *diag = (opts != nullptr) ? opts->diag : nullptr;
    if (diag != nullptr) {
        memset(diag, 0, sizeof(*diag));
        diag->channel_type = opts->channel_type;
        diag->use_tls = opts->use_tls;
        diag->link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (!proven_alloc_is_valid(alloc) || opts == nullptr || out == nullptr ||
        opts->host.size == 0 || opts->host.ptr == nullptr || opts->port == 0 ||
        opts->password.size > RS_SPICE_MAX_PASSWORD_LEN ||
        (opts->password.size > 0 && opts->password.ptr == nullptr) ||
        (opts->ca_pem.size > 0 && opts->ca_pem.ptr == nullptr) ||
        (opts->tls_hostname.size > 0 && opts->tls_hostname.ptr == nullptr)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if (!opts->use_tls && !opts->allow_insecure_plaintext) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = opts->timeout_ms > 0 ? opts->timeout_ms : 5000u;
    proven_net_deadline_t until = proven_net_deadline_in(timeout_ms);

    proven_net_addr_t addrs[8];
    proven_size_t addr_count = 0;
    proven_err_t err = proven_net_resolve(opts->host, opts->port, addrs, 8u, &addr_count);
    if (!proven_is_ok(err)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_DNS_RESOLVE, err, RS_SPICE_LINK_ERR_ERROR);
        return err;
    }
    if (addr_count == 0) {
        rs_diag_fail(diag, RS_SPICE_STAGE_DNS_RESOLVE, PROVEN_ERR_NOT_FOUND, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_NOT_FOUND;
    }
    if (diag != nullptr) {
        diag->resolved_addrs = addr_count;
    }

    proven_err_t conn_err = PROVEN_ERR_REFUSED;
    bool connected = false;
    for (proven_size_t i = 0; i < addr_count; ++i) {
        conn_err = proven_net_connect(addrs[i], until, &out->tcp);
        if (proven_is_ok(conn_err)) {
            connected = true;
            break;
        }
    }
    if (!connected) {
        rs_diag_fail(diag, RS_SPICE_STAGE_TCP_CONNECT, conn_err, RS_SPICE_LINK_ERR_ERROR);
        return conn_err;
    }

    (void)proven_net_conn_set_nodelay(&out->tcp, true);
    proven_transport_t transport = proven_net_conn_transport(&out->tcp);

    proven_cert_store_t *store = nullptr;
    proven_tls_config_t *tls_cfg = nullptr;
    if (opts->use_tls) {
        err = proven_cert_store_create(alloc, &store);
        if (!proven_is_ok(err)) {
            (void)proven_net_close(&out->tcp);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_STORE, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        proven_size_t added = 0;
        if (opts->ca_pem.size > 0) {
            err = proven_cert_store_add_pem(store, opts->ca_pem, &added);
        } else {
            err = proven_cert_store_add_system(store, &added);
        }
        if (!proven_is_ok(err) || added == 0) {
            proven_err_t store_err = proven_is_ok(err) ? PROVEN_ERR_UNTRUSTED : err;
            proven_cert_store_destroy(store);
            (void)proven_net_close(&out->tcp);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_STORE, store_err, RS_SPICE_LINK_ERR_ERROR);
            return store_err;
        }

        proven_tls_options_t tls_opts = {
            .alloc = alloc,
            .anchors = store,
            .verify = PROVEN_TLS_VERIFY_CHAIN,
            .min_version = PROVEN_TLS_VERSION_1_2,
            .max_version = PROVEN_TLS_VERSION_1_3,
        };
        err = proven_tls_config_create(&tls_opts, &tls_cfg);
        if (!proven_is_ok(err)) {
            proven_cert_store_destroy(store);
            (void)proven_net_close(&out->tcp);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_CONFIG, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }

        proven_u8str_view_t sni = opts->tls_hostname.size > 0 ? opts->tls_hostname : opts->host;
        proven_transport_t tls_transport = { 0 };
        err = proven_tls_transport_client(transport, tls_cfg, sni, nullptr, until, &tls_transport);
        if (!proven_is_ok(err)) {
            proven_tls_config_destroy(tls_cfg);
            proven_cert_store_destroy(store);
            (void)proven_net_close(&out->tcp);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_HANDSHAKE, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        transport = tls_transport;
    }

    rs_spice_handshake_opts_t hs = {
        .password = opts->password,
        .connection_id = opts->connection_id,
        .channel_type = opts->channel_type,
        .channel_id = opts->channel_id,
        .channel_caps = opts->channel_caps,
        .max_msg_bytes = opts->max_msg_bytes,
        .diag = diag,
    };

    out->tls_store = store;
    out->tls_config = tls_cfg;
    out->transport = transport;
    out->owns_transport = true;
    err = rs_spice_channel_handshake_internal(transport, &hs, until, out, out_link_err);

    if (!proven_is_ok(err)) {
        rs_spice_channel_close(out);
        return err;
    }
    return PROVEN_OK;
}

void rs_spice_channel_close(rs_spice_channel_t *ch) {
    if (ch == nullptr) return;
    if (ch->owns_transport && proven_transport_is_valid(ch->transport)) {
        (void)proven_transport_close(ch->transport);
    } else if (proven_net_conn_is_open(&ch->tcp)) {
        (void)proven_net_close(&ch->tcp);
    }
    if (ch->tls_config != nullptr) {
        proven_tls_config_destroy(ch->tls_config);
        ch->tls_config = nullptr;
    }
    if (ch->tls_store != nullptr) {
        proven_cert_store_destroy(ch->tls_store);
        ch->tls_store = nullptr;
    }
    rs_spice_channel_reset_fields(ch, false);
}

proven_err_t rs_spice_channel_write_msg(
    rs_spice_channel_t *ch,
    uint16_t type,
    proven_mem_view_t body,
    proven_net_deadline_t until) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (body.size > 0 && body.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (body.size > UINT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }

    uint8_t hdr[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = 0;
    if (ch->mini_header) {
        rs_put_u16_le(hdr + 0, type);
        rs_put_u32_le(hdr + 2, (uint32_t)body.size);
        hdr_len = RS_SPICE_MINI_HEADER_SIZE;
    } else {
        uint64_t serial = ++ch->tx_serial;
        rs_put_u64_le(hdr + 0, serial);
        rs_put_u16_le(hdr + 8, type);
        rs_put_u32_le(hdr + 10, (uint32_t)body.size);
        rs_put_u32_le(hdr + 14, 0u); /* sub_list */
        hdr_len = RS_SPICE_FULL_HEADER_SIZE;
    }

    proven_err_t err = rs_write_all(ch->transport, hdr, hdr_len, until);
    if (!proven_is_ok(err)) {
        return err;
    }
    if (body.size > 0) {
        err = rs_write_all(ch->transport, body.ptr, body.size, until);
        if (!proven_is_ok(err)) {
            return err;
        }
    }
    atomic_fetch_add_explicit(&ch->tx_bytes, (uint64_t)hdr_len + (uint64_t)body.size, memory_order_relaxed);
    atomic_fetch_add_explicit(&ch->tx_msgs, 1u, memory_order_relaxed);
    return PROVEN_OK;
}

static proven_err_t rs_spice_channel_finish_read_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    uint8_t *hdr_buf,
    size_t got_hdr,
    size_t hdr_len,
    proven_net_deadline_t io_until,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    proven_err_t err = PROVEN_OK;
    if (got_hdr < hdr_len) {
        err = rs_read_exact(ch->transport, hdr_buf + got_hdr, hdr_len - got_hdr, io_until);
        if (!proven_is_ok(err)) {
            return err;
        }
    }

    if (ch->mini_header) {
        out_hdr->type = rs_get_u16_le(hdr_buf + 0);
        out_hdr->size = rs_get_u32_le(hdr_buf + 2);
    } else {
        out_hdr->serial = rs_get_u64_le(hdr_buf + 0);
        out_hdr->type = rs_get_u16_le(hdr_buf + 8);
        out_hdr->size = rs_get_u32_le(hdr_buf + 10);
        out_hdr->sub_list = rs_get_u32_le(hdr_buf + 14);
    }

    if ((size_t)out_hdr->size > ch->max_msg_bytes) {
        return PROVEN_ERR_OVERFLOW;
    }

    if (out_hdr->size > 0) {
        if (!proven_alloc_is_valid(alloc)) {
            return PROVEN_ERR_INVALID_ARG;
        }
        proven_result_mem_mut_t mem_res = alloc.alloc_fn(alloc.ctx, out_hdr->size, 1u);
        if (!proven_is_ok(mem_res.err)) {
            return mem_res.err;
        }
        err = rs_read_exact(ch->transport, mem_res.value.ptr, out_hdr->size, io_until);
        if (!proven_is_ok(err)) {
            alloc.free_fn(alloc.ctx, mem_res.value.ptr);
            return err;
        }
        out_body->ptr = mem_res.value.ptr;
        out_body->size = out_hdr->size;
    }

    atomic_fetch_add_explicit(&ch->rx_bytes, (uint64_t)hdr_len + (uint64_t)out_hdr->size, memory_order_relaxed);
    atomic_fetch_add_explicit(&ch->rx_msgs, 1u, memory_order_relaxed);

    if (ch->ack_window > 0 && out_hdr->type != RS_SPICE_MSG_SET_ACK) {
        ++ch->ack_count;
        if (ch->ack_count >= ch->ack_window) {
            ch->ack_count = 0;
            proven_err_t ack_err = rs_spice_channel_write_msg(
                ch, RS_SPICE_MSGC_ACK, (proven_mem_view_t){ 0 }, io_until);
            if (!proven_is_ok(ack_err)) {
                if (out_body->size > 0) {
                    alloc.free_fn(alloc.ctx, out_body->ptr);
                    *out_body = (proven_mem_t){ 0 };
                }
                return ack_err;
            }
        }
    }

    return PROVEN_OK;
}

proven_err_t rs_spice_channel_read_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    proven_net_deadline_t until,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport) ||
        out_hdr == nullptr || out_body == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_hdr = (rs_spice_msg_hdr_t){ 0 };
    *out_body = (proven_mem_t){ 0 };

    uint8_t hdr_buf[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = ch->mini_header ? RS_SPICE_MINI_HEADER_SIZE : RS_SPICE_FULL_HEADER_SIZE;
    return rs_spice_channel_finish_read_msg(
        ch, alloc, hdr_buf, 0u, hdr_len, until, out_hdr, out_body);
}

proven_err_t rs_spice_channel_poll_msg(
    rs_spice_channel_t *ch,
    proven_allocator_t alloc,
    uint32_t poll_timeout_ms,
    uint32_t io_timeout_ms,
    rs_spice_msg_hdr_t *out_hdr,
    proven_mem_t *out_body) {
    if (ch == nullptr || !proven_transport_is_valid(ch->transport) ||
        out_hdr == nullptr || out_body == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_hdr = (rs_spice_msg_hdr_t){ 0 };
    *out_body = (proven_mem_t){ 0 };

    uint8_t hdr_buf[RS_SPICE_FULL_HEADER_SIZE];
    size_t hdr_len = ch->mini_header ? RS_SPICE_MINI_HEADER_SIZE : RS_SPICE_FULL_HEADER_SIZE;
    proven_result_size_t r = proven_transport_read(
        ch->transport,
        (proven_mem_mut_t){ .ptr = hdr_buf, .size = hdr_len },
        proven_net_deadline_in(poll_timeout_ms));
    if (!proven_is_ok(r.err)) {
        return (r.err == PROVEN_ERR_TIMEOUT) ? PROVEN_ERR_AGAIN : r.err;
    }
    if (r.value == 0u) {
        return PROVEN_ERR_EOF;
    }

    return rs_spice_channel_finish_read_msg(
        ch, alloc, hdr_buf, r.value, hdr_len,
        proven_net_deadline_in(io_timeout_ms), out_hdr, out_body);
}

proven_err_t rs_spice_dispatch_msg_list(
    proven_mem_view_t list_body,
    rs_spice_submsg_cb_t cb,
    void *ctx) {
    if (cb == nullptr || list_body.ptr == nullptr || list_body.size < 2u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint16_t count = rs_get_u16_le(list_body.ptr);
    if (count > 256u) {
        return PROVEN_ERR_OVERFLOW;
    }
    size_t offsets_bytes = (size_t)count * 4u;
    size_t hdr_bytes = 0;
    if (PROVEN_CKD_ADD(&hdr_bytes, 2u, offsets_bytes) || list_body.size < hdr_bytes) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    for (uint16_t i = 0; i < count; ++i) {
        uint32_t off = rs_get_u32_le(list_body.ptr + 2u + (size_t)i * 4u);
        size_t sub_hdr_end = 0;
        if (PROVEN_CKD_ADD(&sub_hdr_end, (size_t)off, 6u) || sub_hdr_end > list_body.size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint16_t sub_type = rs_get_u16_le(list_body.ptr + (size_t)off + 0u);
        uint32_t sub_size = rs_get_u32_le(list_body.ptr + (size_t)off + 2u);
        size_t sub_end = 0;
        if (PROVEN_CKD_ADD(&sub_end, sub_hdr_end, (size_t)sub_size) || sub_end > list_body.size) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_mem_view_t sub_body = {
            .ptr = (sub_size > 0u) ? (list_body.ptr + sub_hdr_end) : nullptr,
            .size = (size_t)sub_size,
        };
        proven_err_t err = cb(ctx, sub_type, sub_body);
        if (!proven_is_ok(err)) {
            return err;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_spice_channel_handle_common(
    rs_spice_channel_t *ch,
    const rs_spice_msg_hdr_t *hdr,
    proven_mem_view_t body,
    proven_net_deadline_t until,
    bool *out_handled) {
    if (out_handled != nullptr) {
        *out_handled = false;
    }
    if (ch == nullptr || hdr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    switch (hdr->type) {
    case RS_SPICE_MSG_SET_ACK: {
        if (body.size < 8u || body.ptr == nullptr) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint32_t gen = rs_get_u32_le(body.ptr + 0);
        uint32_t win = rs_get_u32_le(body.ptr + 4);
        ch->ack_generation = gen;
        ch->ack_window = win;
        ch->ack_count = 0;
        uint8_t reply[4];
        rs_put_u32_le(reply, gen);
        if (out_handled != nullptr) *out_handled = true;
        return rs_spice_channel_write_msg(
            ch, RS_SPICE_MSGC_ACK_SYNC,
            (proven_mem_view_t){ .ptr = reply, .size = sizeof(reply) },
            until);
    }
    case RS_SPICE_MSG_PING: {
        if (body.size < 12u || body.ptr == nullptr) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint8_t pong[12];
        memcpy(pong, body.ptr, sizeof(pong));
        if (out_handled != nullptr) *out_handled = true;
        return rs_spice_channel_write_msg(
            ch, RS_SPICE_MSGC_PONG,
            (proven_mem_view_t){ .ptr = pong, .size = sizeof(pong) },
            until);
    }
    case RS_SPICE_MSG_DISCONNECTING:
        if (out_handled != nullptr) *out_handled = true;
        return PROVEN_ERR_EOF;
    case RS_SPICE_MSG_NOTIFY:
        if (out_handled != nullptr) *out_handled = true;
        return PROVEN_OK;
    default:
        return PROVEN_OK;
    }
}

proven_err_t rs_spice_parse_main_init(
    proven_mem_view_t body,
    rs_spice_main_init_t *out) {
    if (out == nullptr || body.ptr == nullptr || body.size < 32u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    out->session_id = rs_get_u32_le(body.ptr + 0);
    out->display_channels_hint = rs_get_u32_le(body.ptr + 4);
    out->supported_mouse_modes = rs_get_u32_le(body.ptr + 8);
    out->current_mouse_mode = rs_get_u32_le(body.ptr + 12);
    out->agent_connected = rs_get_u32_le(body.ptr + 16);
    out->agent_tokens = rs_get_u32_le(body.ptr + 20);
    out->multi_media_time = rs_get_u32_le(body.ptr + 24);
    out->ram_hint = rs_get_u32_le(body.ptr + 28);
    return PROVEN_OK;
}

proven_err_t rs_spice_parse_channels_list(
    proven_mem_view_t body,
    rs_spice_channel_id_t *out_list,
    size_t cap,
    size_t *out_count) {
    if (out_count == nullptr || body.ptr == nullptr || body.size < 4u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t n = rs_get_u32_le(body.ptr);
    size_t needed = 0;
    if (PROVEN_CKD_MUL(&needed, (size_t)n, 2u) ||
        PROVEN_CKD_ADD(&needed, needed, 4u) ||
        body.size < needed) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (cap > 0 && out_list == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    size_t copy_n = (size_t)n < cap ? (size_t)n : cap;
    for (size_t i = 0; i < copy_n; ++i) {
        out_list[i].type = body.ptr[4u + i * 2u];
        out_list[i].id = body.ptr[4u + i * 2u + 1u];
    }
    *out_count = (size_t)n;
    if ((size_t)n > cap) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    return PROVEN_OK;
}

proven_err_t rs_spice_main_send_attach_channels(
    rs_spice_channel_t *ch,
    proven_net_deadline_t until) {
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_MAIN_ATTACH_CHANNELS, (proven_mem_view_t){ 0 }, until);
}

proven_err_t rs_spice_display_send_init(
    rs_spice_channel_t *ch,
    uint8_t pixmap_cache_id,
    int64_t pixmap_cache_size,
    uint8_t glz_dict_id,
    int32_t glz_dict_window_size,
    proven_net_deadline_t until) {
    uint8_t buf[14];
    buf[0] = pixmap_cache_id;
    rs_put_u64_le(buf + 1, (uint64_t)pixmap_cache_size);
    buf[9] = glz_dict_id;
    rs_put_i32_le(buf + 10, glz_dict_window_size);
    return rs_spice_channel_write_msg(
        ch,
        RS_SPICE_MSGC_DISPLAY_INIT,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) },
        until);
}

proven_err_t rs_spice_display_send_preferred_compression(
    rs_spice_channel_t *ch,
    uint8_t image_compression,
    proven_net_deadline_t until) {
    return rs_spice_channel_write_msg(
        ch,
        RS_SPICE_MSGC_DISPLAY_PREFERRED_COMPRESSION,
        (proven_mem_view_t){ .ptr = &image_compression, .size = 1u },
        until);
}

const char *rs_spice_channel_name(uint8_t ch_type) {
    switch (ch_type) {
    case RS_SPICE_CH_MAIN:     return "Main";
    case RS_SPICE_CH_DISPLAY:  return "Display";
    case RS_SPICE_CH_INPUTS:   return "Inputs";
    case RS_SPICE_CH_CURSOR:   return "Cursor";
    case RS_SPICE_CH_PLAYBACK: return "Playback";
    case RS_SPICE_CH_RECORD:   return "Record";
    default:                   return "Channel";
    }
}

const char *rs_spice_link_err_name(rs_spice_link_err_t lerr) {
    switch (lerr) {
    case RS_SPICE_LINK_ERR_OK:                    return "OK";
    case RS_SPICE_LINK_ERR_ERROR:                 return "ERROR";
    case RS_SPICE_LINK_ERR_INVALID_MAGIC:         return "INVALID_MAGIC";
    case RS_SPICE_LINK_ERR_INVALID_DATA:          return "INVALID_DATA";
    case RS_SPICE_LINK_ERR_VERSION_MISMATCH:      return "VERSION_MISMATCH";
    case RS_SPICE_LINK_ERR_NEED_SECURED:          return "NEED_SECURED";
    case RS_SPICE_LINK_ERR_NEED_UNSECURED:        return "NEED_UNSECURED";
    case RS_SPICE_LINK_ERR_PERMISSION_DENIED:     return "PERMISSION_DENIED";
    case RS_SPICE_LINK_ERR_BAD_CONNECTION_ID:     return "BAD_CONNECTION_ID";
    case RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE: return "CHANNEL_NOT_AVAILABLE";
    default:                                      return "UNKNOWN";
    }
}

const char *rs_spice_stage_name(rs_spice_stage_t stage) {
    switch (stage) {
    case RS_SPICE_STAGE_NONE:          return "none";
    case RS_SPICE_STAGE_VALIDATE_ARGS: return "validate_args";
    case RS_SPICE_STAGE_DNS_RESOLVE:   return "dns_resolve";
    case RS_SPICE_STAGE_TCP_CONNECT:   return "tcp_connect";
    case RS_SPICE_STAGE_TLS_STORE:     return "tls_store";
    case RS_SPICE_STAGE_TLS_CONFIG:    return "tls_config";
    case RS_SPICE_STAGE_TLS_HANDSHAKE: return "tls_handshake";
    case RS_SPICE_STAGE_LINK_SEND:     return "link_send";
    case RS_SPICE_STAGE_LINK_HEADER:   return "link_header";
    case RS_SPICE_STAGE_LINK_BODY:     return "link_body";
    case RS_SPICE_STAGE_LINK_REPLY:    return "link_reply";
    case RS_SPICE_STAGE_AUTH_MECH:     return "auth_mech";
    case RS_SPICE_STAGE_AUTH_ENCRYPT:  return "auth_encrypt";
    case RS_SPICE_STAGE_AUTH_SEND:     return "auth_send";
    case RS_SPICE_STAGE_AUTH_RESULT:   return "auth_result";
    default:                           return "unknown";
    }
}

const char *rs_spice_msg_name(uint8_t ch_type, uint16_t msg_type) {
    switch (msg_type) {
    case RS_SPICE_MSG_MIGRATE:           return "MIGRATE";
    case RS_SPICE_MSG_MIGRATE_DATA:      return "MIGRATE_DATA";
    case RS_SPICE_MSG_SET_ACK:           return "SET_ACK";
    case RS_SPICE_MSG_PING:              return "PING";
    case RS_SPICE_MSG_WAIT_FOR_CHANNELS: return "WAIT_FOR_CHANNELS";
    case RS_SPICE_MSG_DISCONNECTING:     return "DISCONNECTING";
    case RS_SPICE_MSG_NOTIFY:            return "NOTIFY";
    case RS_SPICE_MSG_LIST:              return "LIST";
    default: break;
    }

    switch (ch_type) {
    case RS_SPICE_CH_MAIN:
        switch (msg_type) {
        case RS_SPICE_MSG_MAIN_MIGRATE_BEGIN:           return "MAIN_MIGRATE_BEGIN";
        case RS_SPICE_MSG_MAIN_MIGRATE_CANCEL:          return "MAIN_MIGRATE_CANCEL";
        case RS_SPICE_MSG_MAIN_INIT:                    return "MAIN_INIT";
        case RS_SPICE_MSG_MAIN_CHANNELS_LIST:           return "MAIN_CHANNELS_LIST";
        case RS_SPICE_MSG_MAIN_MOUSE_MODE:              return "MAIN_MOUSE_MODE";
        case RS_SPICE_MSG_MAIN_MULTI_MEDIA_TIME:        return "MAIN_MULTI_MEDIA_TIME";
        case RS_SPICE_MSG_MAIN_AGENT_CONNECTED:         return "MAIN_AGENT_CONNECTED";
        case RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED:      return "MAIN_AGENT_DISCONNECTED";
        case RS_SPICE_MSG_MAIN_AGENT_DATA:              return "MAIN_AGENT_DATA";
        case RS_SPICE_MSG_MAIN_AGENT_TOKEN:             return "MAIN_AGENT_TOKEN";
        case RS_SPICE_MSG_MAIN_NAME:                    return "MAIN_NAME";
        case RS_SPICE_MSG_MAIN_UUID:                    return "MAIN_UUID";
        case RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS:  return "MAIN_AGENT_CONNECTED_TOKENS";
        default: break;
        }
        break;
    case RS_SPICE_CH_DISPLAY:
        switch (msg_type) {
        case RS_SPICE_MSG_DISPLAY_MODE:               return "DISPLAY_MODE";
        case RS_SPICE_MSG_DISPLAY_MARK:               return "DISPLAY_MARK";
        case RS_SPICE_MSG_DISPLAY_RESET:              return "DISPLAY_RESET";
        case RS_SPICE_MSG_DISPLAY_COPY_BITS:          return "DISPLAY_COPY_BITS";
        case RS_SPICE_MSG_DISPLAY_INVAL_LIST:         return "DISPLAY_INVAL_LIST";
        case RS_SPICE_MSG_DISPLAY_INVAL_ALL_PIXMAPS:  return "DISPLAY_INVAL_ALL_PIXMAPS";
        case RS_SPICE_MSG_DISPLAY_INVAL_PALETTE:      return "DISPLAY_INVAL_PALETTE";
        case RS_SPICE_MSG_DISPLAY_INVAL_ALL_PALETTES: return "DISPLAY_INVAL_ALL_PALETTES";
        case RS_SPICE_MSG_DISPLAY_STREAM_CREATE:      return "DISPLAY_STREAM_CREATE";
        case RS_SPICE_MSG_DISPLAY_STREAM_DATA:        return "DISPLAY_STREAM_DATA";
        case RS_SPICE_MSG_DISPLAY_STREAM_CLIP:        return "DISPLAY_STREAM_CLIP";
        case RS_SPICE_MSG_DISPLAY_STREAM_DESTROY:     return "DISPLAY_STREAM_DESTROY";
        case RS_SPICE_MSG_DISPLAY_STREAM_DESTROY_ALL: return "DISPLAY_STREAM_DESTROY_ALL";
        case RS_SPICE_MSG_DISPLAY_DRAW_FILL:          return "DISPLAY_DRAW_FILL";
        case RS_SPICE_MSG_DISPLAY_DRAW_OPAQUE:        return "DISPLAY_DRAW_OPAQUE";
        case RS_SPICE_MSG_DISPLAY_DRAW_COPY:          return "DISPLAY_DRAW_COPY";
        case RS_SPICE_MSG_DISPLAY_DRAW_BLEND:         return "DISPLAY_DRAW_BLEND";
        case RS_SPICE_MSG_DISPLAY_DRAW_BLACKNESS:     return "DISPLAY_DRAW_BLACKNESS";
        case RS_SPICE_MSG_DISPLAY_DRAW_WHITENESS:     return "DISPLAY_DRAW_WHITENESS";
        case RS_SPICE_MSG_DISPLAY_DRAW_INVERS:        return "DISPLAY_DRAW_INVERS";
        case RS_SPICE_MSG_DISPLAY_DRAW_ROP3:          return "DISPLAY_DRAW_ROP3";
        case RS_SPICE_MSG_DISPLAY_DRAW_STROKE:        return "DISPLAY_DRAW_STROKE";
        case RS_SPICE_MSG_DISPLAY_DRAW_TEXT:          return "DISPLAY_DRAW_TEXT";
        case RS_SPICE_MSG_DISPLAY_DRAW_TRANSPARENT:   return "DISPLAY_DRAW_TRANSPARENT";
        case RS_SPICE_MSG_DISPLAY_DRAW_ALPHA_BLEND:   return "DISPLAY_DRAW_ALPHA_BLEND";
        case RS_SPICE_MSG_DISPLAY_SURFACE_CREATE:     return "DISPLAY_SURFACE_CREATE";
        case RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY:    return "DISPLAY_SURFACE_DESTROY";
        case RS_SPICE_MSG_DISPLAY_STREAM_DATA_SIZED:  return "DISPLAY_STREAM_DATA_SIZED";
        case RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG:    return "DISPLAY_MONITORS_CONFIG";
        case RS_SPICE_MSG_DISPLAY_DRAW_COMPOSITE:     return "DISPLAY_DRAW_COMPOSITE";
        default: break;
        }
        break;
    case RS_SPICE_CH_CURSOR:
        switch (msg_type) {
        case RS_SPICE_MSG_CURSOR_INIT:      return "CURSOR_INIT";
        case RS_SPICE_MSG_CURSOR_RESET:     return "CURSOR_RESET";
        case RS_SPICE_MSG_CURSOR_SET:       return "CURSOR_SET";
        case RS_SPICE_MSG_CURSOR_MOVE:      return "CURSOR_MOVE";
        case RS_SPICE_MSG_CURSOR_HIDE:      return "CURSOR_HIDE";
        case RS_SPICE_MSG_CURSOR_TRAIL:     return "CURSOR_TRAIL";
        case RS_SPICE_MSG_CURSOR_INVAL_ONE: return "CURSOR_INVAL_ONE";
        case RS_SPICE_MSG_CURSOR_INVAL_ALL: return "CURSOR_INVAL_ALL";
        default: break;
        }
        break;
    case RS_SPICE_CH_INPUTS:
        switch (msg_type) {
        case RS_SPICE_MSG_INPUTS_INIT:          return "INPUTS_INIT";
        case RS_SPICE_MSG_INPUTS_KEY_MODIFIERS: return "INPUTS_KEY_MODIFIERS";
        case RS_SPICE_MSG_INPUTS_MOUSE_MOTION_ACK: return "INPUTS_MOUSE_MOTION_ACK";
        default: break;
        }
        break;
    default:
        break;
    }
    return "MSG_UNKNOWN";
}

const char *rs_spice_image_type_name(uint8_t img_type) {
    switch (img_type) {
    case RS_SPICE_IMAGE_TYPE_BITMAP:              return "BITMAP";
    case RS_SPICE_IMAGE_TYPE_QUIC:                return "QUIC";
    case RS_SPICE_IMAGE_TYPE_LZ_PLT:              return "LZ_PLT";
    case RS_SPICE_IMAGE_TYPE_LZ_RGB:              return "LZ_RGB";
    case RS_SPICE_IMAGE_TYPE_GLZ_RGB:             return "GLZ_RGB";
    case RS_SPICE_IMAGE_TYPE_FROM_CACHE:          return "FROM_CACHE";
    case RS_SPICE_IMAGE_TYPE_SURFACE:             return "SURFACE";
    case RS_SPICE_IMAGE_TYPE_JPEG:                return "JPEG";
    case RS_SPICE_IMAGE_TYPE_FROM_CACHE_LOSSLESS: return "FROM_CACHE_LOSSLESS";
    case RS_SPICE_IMAGE_TYPE_ZLIB_GLZ_RGB:        return "ZLIB_GLZ_RGB";
    case RS_SPICE_IMAGE_TYPE_JPEG_ALPHA:          return "JPEG_ALPHA";
    case RS_SPICE_IMAGE_TYPE_LZ4:                 return "LZ4";
    default:                                      return "UNKNOWN";
    }
}

static void rs_format_magic_preview(const uint8_t m[4], char *ascii_out) {
    for (size_t i = 0; i < 4u; ++i) {
        uint8_t c = m[i];
        ascii_out[i] = (c >= 0x20u && c <= 0x7eu) ? (char)c : '.';
    }
    ascii_out[4] = '\0';
}

void rs_spice_format_diag(
    const rs_spice_diag_t *diag,
    const char *host,
    uint16_t port,
    char *out,
    size_t out_cap) {
    if (out == nullptr || out_cap == 0u) return;
    if (diag == nullptr) {
        snprintf(out, out_cap, "Connection failed (no diagnostics)");
        out[out_cap - 1u] = '\0';
        return;
    }

    const char *ch_name = rs_spice_channel_name(diag->channel_type);
    const char *st_name = rs_spice_stage_name(diag->stage);
    const char *err_name = proven_err_name(diag->err);
    const char *tgt_host = (host != nullptr && host[0] != '\0') ? host : "<empty>";

    char detail[256];
    detail[0] = '\0';

    switch (diag->stage) {
    case RS_SPICE_STAGE_VALIDATE_ARGS:
        snprintf(detail, sizeof(detail),
                 "invalid connection parameters (check host, port 1..65535, or TLS setting)");
        break;

    case RS_SPICE_STAGE_DNS_RESOLVE:
        if (diag->err == PROVEN_ERR_NOT_FOUND || diag->err == PROVEN_ERR_INVALID_FORMAT) {
            snprintf(detail, sizeof(detail),
                     "invalid address or hostname could not be resolved");
        } else {
            snprintf(detail, sizeof(detail), "DNS lookup failed (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_TCP_CONNECT:
        if (diag->err == PROVEN_ERR_REFUSED) {
            snprintf(detail, sizeof(detail),
                     "TCP connection refused (port %u closed or SPICE not listening)", (unsigned)port);
        } else if (diag->err == PROVEN_ERR_TIMEOUT) {
            snprintf(detail, sizeof(detail),
                     "TCP connect timed out (host unreachable or blocked by firewall)");
        } else if (diag->err == PROVEN_ERR_UNREACHABLE) {
            snprintf(detail, sizeof(detail), "network/host unreachable (no route to host)");
        } else if (diag->err == PROVEN_ERR_RESET) {
            snprintf(detail, sizeof(detail), "TCP connection reset by peer");
        } else {
            snprintf(detail, sizeof(detail), "TCP connect failed (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_TLS_STORE:
    case RS_SPICE_STAGE_TLS_CONFIG:
        snprintf(detail, sizeof(detail),
                 "failed to load TLS CA certificate/trust store (%s)", proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_TLS_HANDSHAKE:
        if (diag->err == PROVEN_ERR_UNTRUSTED) {
            snprintf(detail, sizeof(detail),
                     "TLS certificate untrusted by CA/system store (provide CA PEM or check server cert)");
        } else if (diag->err == PROVEN_ERR_NAME_MISMATCH) {
            snprintf(detail, sizeof(detail),
                     "TLS certificate hostname does not match \"%s\"", tgt_host);
        } else if (diag->err == PROVEN_ERR_EXPIRED || diag->err == PROVEN_ERR_NOT_YET_VALID) {
            snprintf(detail, sizeof(detail),
                     "TLS certificate date invalid (%s)", proven_err_message(diag->err));
        } else if (diag->err == PROVEN_ERR_PROTOCOL) {
            snprintf(detail, sizeof(detail),
                     "non-TLS server response during TLS handshake (port may use plaintext SPICE; try unchecking Verify TLS)");
        } else if (diag->err == PROVEN_ERR_EOF || diag->err == PROVEN_ERR_RESET) {
            snprintf(detail, sizeof(detail),
                     "server closed connection during TLS handshake (port may expect plaintext SPICE)");
        } else if (diag->err == PROVEN_ERR_TIMEOUT) {
            snprintf(detail, sizeof(detail),
                     "TLS handshake timed out waiting for server ServerHello");
        } else {
            snprintf(detail, sizeof(detail),
                     "TLS handshake failed (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_LINK_SEND:
    case RS_SPICE_STAGE_AUTH_SEND:
        snprintf(detail, sizeof(detail),
                 "failed writing SPICE handshake packet (%s)", proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_LINK_HEADER:
        if (diag->have_peer_header) {
            uint32_t m = rs_get_u32_le(diag->peer_magic);
            if (m != RS_SPICE_MAGIC) {
                char ascii[8];
                rs_format_magic_preview(diag->peer_magic, ascii);
                if (memcmp(diag->peer_magic, "RFB ", 4u) == 0) {
                    snprintf(detail, sizeof(detail),
                             "peer answered with VNC/RFB banner \"RFB \" instead of SPICE \"REDQ\" (wrong protocol/port)");
                } else if (memcmp(diag->peer_magic, "HTTP", 4u) == 0) {
                    snprintf(detail, sizeof(detail),
                             "peer answered with HTTP banner \"HTTP\" instead of SPICE \"REDQ\"");
                } else if (memcmp(diag->peer_magic, "SSH-", 4u) == 0) {
                    snprintf(detail, sizeof(detail),
                             "peer answered with SSH banner \"SSH-\" instead of SPICE \"REDQ\"");
                } else if (diag->peer_magic[0] == 0x16u && diag->peer_magic[1] == 0x03u) {
                    snprintf(detail, sizeof(detail),
                             "peer sent a TLS record (%02X %02X %02X %02X) on plaintext connection (enable Verify TLS)",
                             diag->peer_magic[0], diag->peer_magic[1], diag->peer_magic[2], diag->peer_magic[3]);
                } else {
                    snprintf(detail, sizeof(detail),
                             "unexpected server response magic \"%s\" [%02X %02X %02X %02X], expected \"REDQ\"",
                             ascii, diag->peer_magic[0], diag->peer_magic[1], diag->peer_magic[2], diag->peer_magic[3]);
                }
            } else if (diag->peer_major != RS_SPICE_VERSION_MAJOR ||
                       diag->peer_minor != RS_SPICE_VERSION_MINOR) {
                snprintf(detail, sizeof(detail),
                         "SPICE protocol version mismatch (server version %u.%u, expected %u.%u)",
                         (unsigned)diag->peer_major, (unsigned)diag->peer_minor,
                         (unsigned)RS_SPICE_VERSION_MAJOR, (unsigned)RS_SPICE_VERSION_MINOR);
            } else {
                snprintf(detail, sizeof(detail),
                         "invalid SPICE RedLink reply body size %u bytes (expected %u..%u)",
                         (unsigned)diag->peer_body_size,
                         (unsigned)RS_SPICE_LINK_REPLY_MIN_BODY,
                         (unsigned)RS_SPICE_MAX_LINK_SIZE);
            }
        } else if (diag->err == PROVEN_ERR_EOF) {
            snprintf(detail, sizeof(detail),
                     "server closed connection before sending SPICE RedLink greeting");
        } else if (diag->err == PROVEN_ERR_TIMEOUT) {
            snprintf(detail, sizeof(detail),
                     "timed out waiting for SPICE RedLink greeting (if port requires TLS, enable Verify TLS)");
        } else {
            snprintf(detail, sizeof(detail),
                     "failed reading SPICE RedLink header (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_LINK_BODY:
        snprintf(detail, sizeof(detail),
                 "incomplete SPICE RedLink body (%u bytes advertised, %s)",
                 (unsigned)diag->peer_body_size, proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_LINK_REPLY:
        if (diag->link_err == RS_SPICE_LINK_ERR_NEED_SECURED) {
            snprintf(detail, sizeof(detail),
                     "server rejected plaintext link (SpiceLinkErr=NEED_SECURED; enable Verify TLS)");
        } else if (diag->link_err == RS_SPICE_LINK_ERR_NEED_UNSECURED) {
            snprintf(detail, sizeof(detail),
                     "server rejected TLS on this channel (SpiceLinkErr=NEED_UNSECURED; uncheck Verify TLS)");
        } else if (diag->link_err == RS_SPICE_LINK_ERR_PERMISSION_DENIED) {
            snprintf(detail, sizeof(detail),
                     "server denied link setup (SpiceLinkErr=PERMISSION_DENIED)");
        } else if (diag->link_err == RS_SPICE_LINK_ERR_BAD_CONNECTION_ID) {
            snprintf(detail, sizeof(detail),
                     "server rejected session connection ID (SpiceLinkErr=BAD_CONNECTION_ID)");
        } else if (diag->link_err == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            snprintf(detail, sizeof(detail),
                     "%s channel unavailable on server (SpiceLinkErr=CHANNEL_NOT_AVAILABLE)", ch_name);
        } else if (diag->link_err != RS_SPICE_LINK_ERR_OK) {
            snprintf(detail, sizeof(detail),
                     "server returned SpiceLinkErr=%s (%u)",
                     rs_spice_link_err_name(diag->link_err), (unsigned)diag->link_err);
        } else {
            snprintf(detail, sizeof(detail),
                     "malformed SpiceLinkReply packet (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_AUTH_MECH:
        if (diag->err == PROVEN_ERR_UNSUPPORTED) {
            if ((diag->peer_common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SASL)) != 0u) {
                snprintf(detail, sizeof(detail),
                         "server only offers SASL authentication; SPICE ticket auth unsupported (common_caps=0x%x)",
                         (unsigned)diag->peer_common_caps);
            } else {
                snprintf(detail, sizeof(detail),
                         "server does not support SPICE ticket auth (common_caps=0x%x)",
                         (unsigned)diag->peer_common_caps);
            }
        } else {
            snprintf(detail, sizeof(detail),
                     "failed sending auth mechanism selection (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_AUTH_ENCRYPT:
        snprintf(detail, sizeof(detail),
                 "failed encrypting SPICE password with server RSA key (%s)",
                 proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_AUTH_RESULT:
        if (diag->link_err == RS_SPICE_LINK_ERR_PERMISSION_DENIED) {
            snprintf(detail, sizeof(detail),
                     "wrong SPICE password or ticket rejected (SpiceLinkErr=PERMISSION_DENIED)");
        } else if (diag->link_err != RS_SPICE_LINK_ERR_OK) {
            snprintf(detail, sizeof(detail),
                     "authentication rejected by server (SpiceLinkErr=%s (%u))",
                     rs_spice_link_err_name(diag->link_err), (unsigned)diag->link_err);
        } else {
            snprintf(detail, sizeof(detail),
                     "failed reading authentication result (%s)", proven_err_message(diag->err));
        }
        break;

    default:
        snprintf(detail, sizeof(detail), "%s", proven_err_message(diag->err));
        break;
    }

    snprintf(out, out_cap, "[%s] %s:%u (%s): %s [%s]",
             ch_name, tgt_host, (unsigned)port, st_name, detail, err_name);
    out[out_cap - 1u] = '\0';
}

void rs_spice_channel_get_stats(
    const rs_spice_channel_t *ch,
    uint64_t *rx_bytes,
    uint64_t *tx_bytes,
    uint64_t *rx_msgs,
    uint64_t *tx_msgs) {
    if (ch == nullptr) {
        if (rx_bytes != nullptr) *rx_bytes = 0u;
        if (tx_bytes != nullptr) *tx_bytes = 0u;
        if (rx_msgs != nullptr) *rx_msgs = 0u;
        if (tx_msgs != nullptr) *tx_msgs = 0u;
        return;
    }
    if (rx_bytes != nullptr) *rx_bytes = atomic_load_explicit(&ch->rx_bytes, memory_order_relaxed);
    if (tx_bytes != nullptr) *tx_bytes = atomic_load_explicit(&ch->tx_bytes, memory_order_relaxed);
    if (rx_msgs != nullptr) *rx_msgs = atomic_load_explicit(&ch->rx_msgs, memory_order_relaxed);
    if (tx_msgs != nullptr) *tx_msgs = atomic_load_explicit(&ch->tx_msgs, memory_order_relaxed);
}

void rs_bw_meter_init(rs_bw_meter_t *m) {
    if (m == nullptr) return;
    memset(m, 0, sizeof(*m));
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
            m->rx_bps = (drx <= UINT64_MAX / 1000u) ? ((drx * 1000u) / dt_ms) : ((drx / dt_ms) * 1000u);
            m->tx_bps = (dtx <= UINT64_MAX / 1000u) ? ((dtx * 1000u) / dt_ms) : ((dtx / dt_ms) * 1000u);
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
