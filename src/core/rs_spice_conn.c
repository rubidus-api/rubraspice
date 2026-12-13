/* SPDX-License-Identifier: MIT */
#include "rs_spice_conn.h"

#include "rs_rsa_oaep.h"
#include "rs_wire.h"

#include <string.h>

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

proven_err_t rs_spice_channel_handshake_transport(
    proven_transport_t t,
    const rs_spice_handshake_opts_t *opts,
    proven_net_deadline_t until,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err) {
    if (out_link_err != nullptr) {
        *out_link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (!proven_transport_is_valid(t) || opts == nullptr || out == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (opts->password.size > RS_SPICE_MAX_PASSWORD_LEN) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (opts->password.size > 0 && opts->password.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    out->transport = t;
    out->owns_transport = false;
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
        return err;
    }

    err = rs_write_all(t, mess_buf, mess_len, until);
    if (!proven_is_ok(err)) {
        return err;
    }

    uint8_t reply_buf[RS_SPICE_LINK_HEADER_SIZE + RS_SPICE_MAX_LINK_SIZE];
    err = rs_read_exact(t, reply_buf, RS_SPICE_LINK_HEADER_SIZE, until);
    if (!proven_is_ok(err)) {
        return err;
    }

    uint32_t magic = rs_get_u32_le(reply_buf + 0);
    uint32_t major = rs_get_u32_le(reply_buf + 4);
    uint32_t minor = rs_get_u32_le(reply_buf + 8);
    uint32_t size = rs_get_u32_le(reply_buf + 12);
    if (magic != RS_SPICE_MAGIC) {
        return PROVEN_ERR_PROTOCOL;
    }
    if (major != RS_SPICE_VERSION_MAJOR || minor != RS_SPICE_VERSION_MINOR) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (size < RS_SPICE_LINK_REPLY_MIN_BODY || size > RS_SPICE_MAX_LINK_SIZE) {
        return PROVEN_ERR_PROTOCOL;
    }

    err = rs_read_exact(t, reply_buf + RS_SPICE_LINK_HEADER_SIZE, size, until);
    if (!proven_is_ok(err)) {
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
        return PROVEN_ERR_PROTOCOL;
    }

    if (out_link_err != nullptr) {
        *out_link_err = (rs_spice_link_err_t)reply.error;
    }
    if (reply.error != RS_SPICE_LINK_ERR_OK) {
        return PROVEN_ERR_PERMISSION;
    }

    /* Send SpiceLinkAuthMechanism if server supports AUTH_SELECTION */
    if ((reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION)) != 0u) {
        if ((reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE)) == 0u) {
            return PROVEN_ERR_UNSUPPORTED;
        }
        uint8_t mech[4];
        rs_put_u32_le(mech, RS_SPICE_COMMON_CAP_AUTH_SPICE);
        err = rs_write_all(t, mech, sizeof(mech), until);
        if (!proven_is_ok(err)) {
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
        return err;
    }

    err = rs_write_all(t, cipher, sizeof(cipher), until);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = cipher, .size = sizeof(cipher) });
    if (!proven_is_ok(err)) {
        return err;
    }

    uint8_t auth_res_buf[4];
    err = rs_read_exact(t, auth_res_buf, sizeof(auth_res_buf), until);
    if (!proven_is_ok(err)) {
        return err;
    }
    uint32_t auth_res = rs_get_u32_le(auth_res_buf);
    if (out_link_err != nullptr) {
        *out_link_err = (rs_spice_link_err_t)auth_res;
    }
    if (auth_res != RS_SPICE_LINK_ERR_OK) {
        return PROVEN_ERR_PERMISSION;
    }

    out->common_caps = reply.common_caps;
    out->channel_caps = reply.channel_caps;
    out->mini_header = (reply.common_caps & (1u << RS_SPICE_COMMON_CAP_MINI_HEADER)) != 0u;
    return PROVEN_OK;
}

proven_err_t rs_spice_channel_connect(
    proven_allocator_t alloc,
    const rs_spice_connect_options_t *opts,
    rs_spice_channel_t *out,
    rs_spice_link_err_t *out_link_err) {
    if (out_link_err != nullptr) {
        *out_link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (opts == nullptr || out == nullptr || opts->host.size == 0 || opts->port == 0) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (!opts->use_tls && !opts->allow_insecure_plaintext) {
        return PROVEN_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));
    uint32_t timeout_ms = opts->timeout_ms > 0 ? opts->timeout_ms : 5000u;
    proven_net_deadline_t until = proven_net_deadline_in(timeout_ms);

    proven_net_addr_t addrs[8];
    proven_size_t addr_count = 0;
    proven_err_t err = proven_net_resolve(opts->host, opts->port, addrs, 8u, &addr_count);
    if (!proven_is_ok(err)) {
        return err;
    }
    if (addr_count == 0) {
        return PROVEN_ERR_NOT_FOUND;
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
            return err;
        }
        proven_size_t added = 0;
        if (opts->ca_pem.size > 0) {
            err = proven_cert_store_add_pem(store, opts->ca_pem, &added);
        } else {
            err = proven_cert_store_add_system(store, &added);
        }
        if (!proven_is_ok(err) || added == 0) {
            proven_cert_store_destroy(store);
            (void)proven_net_close(&out->tcp);
            return proven_is_ok(err) ? PROVEN_ERR_UNTRUSTED : err;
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
            return err;
        }

        proven_u8str_view_t sni = opts->tls_hostname.size > 0 ? opts->tls_hostname : opts->host;
        proven_transport_t tls_transport = { 0 };
        err = proven_tls_transport_client(transport, tls_cfg, sni, nullptr, until, &tls_transport);
        if (!proven_is_ok(err)) {
            proven_tls_config_destroy(tls_cfg);
            proven_cert_store_destroy(store);
            (void)proven_net_close(&out->tcp);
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
    };

    out->tls_store = store;
    out->tls_config = tls_cfg;
    err = rs_spice_channel_handshake_transport(transport, &hs, until, out, out_link_err);
    out->owns_transport = true;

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
    memset(ch, 0, sizeof(*ch));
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
        return r.err;
    }
    if (r.value == 0u) {
        return PROVEN_ERR_EOF;
    }

    return rs_spice_channel_finish_read_msg(
        ch, alloc, hdr_buf, r.value, hdr_len,
        proven_net_deadline_in(io_timeout_ms), out_hdr, out_body);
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
    if (n > 0 && out_list == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    size_t copy_n = (size_t)n < cap ? (size_t)n : cap;
    for (size_t i = 0; i < copy_n; ++i) {
        out_list[i].type = body.ptr[4u + i * 2u];
        out_list[i].id = body.ptr[4u + i * 2u + 1u];
    }
    *out_count = (size_t)n;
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
