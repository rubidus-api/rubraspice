/* SPDX-License-Identifier: MIT */
#include "rs_spice_conn_internal.h"

#include "rs_rsa_oaep.h"
#include "rs_wire.h"

#include <string.h>

static bool rs_u8view_has_nul(proven_u8str_view_t v) {
    return (v.size > 0u && v.ptr != nullptr && memchr(v.ptr, 0, v.size) != nullptr);
}

static size_t rs_spice_default_max_msg_bytes(uint8_t channel_type) {
    switch (channel_type) {
    case RS_SPICE_CH_DISPLAY:
    case RS_SPICE_CH_WEBDAV:
        return RS_SPICE_DEFAULT_MAX_MSG_BYTES;
    case RS_SPICE_CH_MAIN:
    case RS_SPICE_CH_CURSOR:
    case RS_SPICE_CH_PLAYBACK:
    case RS_SPICE_CH_RECORD:
    case RS_SPICE_CH_USBREDIR:
        return (4u * 1024u * 1024u);
    default:
        return (1u * 1024u * 1024u);
    }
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
    if (major != RS_SPICE_VERSION_MAJOR || minor < RS_SPICE_VERSION_MINOR) {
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
    const bool require_sasl = (opts->auth_mode == RS_SPICE_AUTH_SASL || opts->username.size > 0u);
    if ((opts->auth_mode == RS_SPICE_AUTH_SASL && opts->sasl_provider == nullptr) ||
        (opts->username.size > 0u && (opts->auth_mode == RS_SPICE_AUTH_SPICE || opts->sasl_provider == nullptr))) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    const bool sasl_enabled = (opts->sasl_provider != nullptr && opts->auth_mode != RS_SPICE_AUTH_SPICE);
    const size_t max_pw_len = sasl_enabled ? RS_SASL_MAX_PASSWORD_LEN : RS_SPICE_MAX_PASSWORD_LEN;
    if (opts->password.size > max_pw_len || opts->username.size > RS_SASL_MAX_USERNAME_LEN) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if ((opts->password.size > 0 && opts->password.ptr == nullptr) ||
        (opts->username.size > 0 && opts->username.ptr == nullptr) ||
        (opts->host.size > 0 && opts->host.ptr == nullptr) ||
        rs_u8view_has_nul(opts->password) ||
        rs_u8view_has_nul(opts->username) ||
        rs_u8view_has_nul(opts->host)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if (sasl_enabled && !proven_alloc_is_valid(opts->alloc)) {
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
        : rs_spice_default_max_msg_bytes(opts->channel_type);
    memset(out->auth_mech, 0, sizeof(out->auth_mech));
    out->auth_ssf = 0u;

    uint32_t req_common_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION)
                             | (1u << RS_SPICE_COMMON_CAP_MINI_HEADER);
    if (!require_sasl) {
        req_common_caps |= (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE);
    }
    if (sasl_enabled) {
        req_common_caps |= (1u << RS_SPICE_COMMON_CAP_AUTH_SASL);
    }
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
    if (major != RS_SPICE_VERSION_MAJOR || minor < RS_SPICE_VERSION_MINOR) {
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
    bool use_sasl = false;
    if ((reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION)) != 0u) {
        bool srv_spice = (reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE)) != 0u;
        bool srv_sasl = (reply.common_caps & (1u << RS_SPICE_COMMON_CAP_AUTH_SASL)) != 0u;

        if (sasl_enabled && srv_sasl && (require_sasl || !srv_spice)) {
            use_sasl = true;
        } else if (srv_spice && !require_sasl) {
            use_sasl = false;
        } else {
            if (diag != nullptr) {
                diag->peer_common_caps = reply.common_caps;
            }
            rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_MECH, PROVEN_ERR_UNSUPPORTED, RS_SPICE_LINK_ERR_OK);
            return PROVEN_ERR_UNSUPPORTED;
        }

        uint8_t mech[4];
        rs_put_u32_le(
            mech,
            use_sasl ? RS_SPICE_COMMON_CAP_AUTH_SASL : RS_SPICE_COMMON_CAP_AUTH_SPICE);
        err = rs_write_all(t, mech, sizeof(mech), until);
        if (!proven_is_ok(err)) {
            rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_MECH, err, RS_SPICE_LINK_ERR_OK);
            return err;
        }
    } else if (require_sasl) {
        if (diag != nullptr) {
            diag->peer_common_caps = reply.common_caps;
        }
        rs_diag_fail(diag, RS_SPICE_STAGE_AUTH_MECH, PROVEN_ERR_UNSUPPORTED, RS_SPICE_LINK_ERR_OK);
        return PROVEN_ERR_UNSUPPORTED;
    }

    if (use_sasl) {
        rs_sasl_params_t sparams = {
            .alloc = opts->alloc,
            .service = PROVEN_LIT("spice"),
            .host = opts->host,
            .username = opts->username,
            .password = opts->password,
            .use_tls = opts->use_tls,
            .allow_insecure_plain = opts->allow_insecure_sasl_plain,
        };
        rs_sasl_result_t sres = { 0 };
        rs_spice_link_err_t sasl_lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_sasl_stage_t sstage = RS_SASL_STAGE_MECHLIST;
        char chosen_mech[32] = { 0 };
        err = rs_sasl_handshake(
            opts->alloc,
            t,
            out->owns_transport,
            opts->sasl_provider,
            &sparams,
            until,
            &sres,
            &sasl_lerr,
            &sstage,
            chosen_mech);
        if (diag != nullptr && chosen_mech[0] != '\0') {
            memcpy(diag->sasl_mech, chosen_mech, sizeof(diag->sasl_mech));
        }
        if (out_link_err != nullptr && sstage == RS_SASL_STAGE_RESULT) {
            *out_link_err = sasl_lerr;
        }
        if (!proven_is_ok(err)) {
            rs_spice_stage_t fail_stage = RS_SPICE_STAGE_AUTH_RESULT;
            switch (sstage) {
            case RS_SASL_STAGE_MECHLIST: fail_stage = RS_SPICE_STAGE_SASL_MECHLIST; break;
            case RS_SASL_STAGE_START:    fail_stage = RS_SPICE_STAGE_SASL_START; break;
            case RS_SASL_STAGE_STEP:     fail_stage = RS_SPICE_STAGE_SASL_STEP; break;
            case RS_SASL_STAGE_LAYER:    fail_stage = RS_SPICE_STAGE_SASL_LAYER; break;
            case RS_SASL_STAGE_RESULT:
            default:                     fail_stage = RS_SPICE_STAGE_AUTH_RESULT; break;
            }
            rs_diag_fail(
                diag,
                fail_stage,
                err,
                (sstage == RS_SASL_STAGE_RESULT) ? sasl_lerr : RS_SPICE_LINK_ERR_OK);
            return err;
        }
        memcpy(out->auth_mech, sres.mech, sizeof(out->auth_mech));
        out->auth_ssf = sres.ssf;
        if (sres.transport_wrapped) {
            out->transport = sres.wrapped_transport;
            out->owns_transport = true;
        }
    } else {
        if (opts->password.size > RS_SPICE_MAX_PASSWORD_LEN) {
            rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_OK);
            return PROVEN_ERR_INVALID_ARG;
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
        memcpy(out->auth_mech, "SPICE", 6u);
        out->auth_ssf = 0u;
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
    if (diag != nullptr) {
        memset(diag, 0, sizeof(*diag));
        diag->channel_type = opts->channel_type;
        diag->link_err = RS_SPICE_LINK_ERR_ERROR;
    }
    if (!proven_transport_is_valid(t) || opts == nullptr || out == nullptr) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    out->transport = t;
    out->owns_transport = false;
    return rs_spice_channel_handshake_internal(t, opts, until, out, out_link_err);
}

/* Closes the plain connection before TLS owns it: the tunnel's, or the socket. */
static void rs_close_plain(rs_spice_channel_t *ch) {
    if (proven_transport_is_valid(ch->tunnel_conn)) {
        (void)proven_transport_close(ch->tunnel_conn);
        ch->tunnel_conn = (proven_transport_t){ 0 };
    } else {
        (void)proven_net_close(&ch->tcp);
    }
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
    const bool sasl_enabled = (opts != nullptr && opts->sasl_provider != nullptr &&
                               opts->auth_mode != RS_SPICE_AUTH_SPICE);
    const size_t max_pw_len = sasl_enabled ? RS_SASL_MAX_PASSWORD_LEN : RS_SPICE_MAX_PASSWORD_LEN;
    if (!proven_alloc_is_valid(alloc) || opts == nullptr || out == nullptr ||
        opts->host.size == 0 || opts->host.ptr == nullptr || opts->port == 0 ||
        (opts->auth_mode == RS_SPICE_AUTH_SASL && opts->sasl_provider == nullptr) ||
        (opts->username.size > 0u &&
         (opts->auth_mode == RS_SPICE_AUTH_SPICE || opts->sasl_provider == nullptr)) ||
        opts->password.size > max_pw_len ||
        opts->username.size > RS_SASL_MAX_USERNAME_LEN ||
        (opts->password.size > 0 && opts->password.ptr == nullptr) ||
        (opts->username.size > 0 && opts->username.ptr == nullptr) ||
        (opts->ca_pem.size > 0 && opts->ca_pem.ptr == nullptr) ||
        (opts->tls_hostname.size > 0 && opts->tls_hostname.ptr == nullptr) ||
        rs_u8view_has_nul(opts->host) ||
        rs_u8view_has_nul(opts->password) ||
        rs_u8view_has_nul(opts->username) ||
        rs_u8view_has_nul(opts->tls_hostname)) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }
    if (!opts->use_tls && !opts->allow_insecure_plaintext) {
        rs_diag_fail(diag, RS_SPICE_STAGE_VALIDATE_ARGS, PROVEN_ERR_INVALID_ARG, RS_SPICE_LINK_ERR_ERROR);
        return PROVEN_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = opts->timeout_ms > 0 ? opts->timeout_ms : 5000u;

    proven_transport_t transport = { 0 };
    proven_net_deadline_t until = proven_net_deadline_in(timeout_ms);
    proven_err_t err = PROVEN_OK;
    if (opts->tunnel != nullptr) {
        uint32_t ip = opts->tunnel_ip;
        if (ip == 0u) err = rs_tunnel_parse_ipv4(opts->host, &ip);
        if (!proven_is_ok(err)) {
            rs_diag_fail(diag, RS_SPICE_STAGE_DNS_RESOLVE, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        if (diag != nullptr) diag->resolved_addrs = 1u;
        err = rs_tunnel_dial(opts->tunnel, ip, opts->port, until, &out->tunnel_conn);
        if (!proven_is_ok(err)) {
            rs_diag_fail(diag, RS_SPICE_STAGE_TCP_CONNECT, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        transport = out->tunnel_conn;
    } else if (opts->dial != nullptr) {
        err = opts->dial(opts->dial_ctx, until, &out->tunnel_conn);
        if (!proven_is_ok(err)) {
            rs_diag_fail(diag, RS_SPICE_STAGE_TCP_CONNECT, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        transport = out->tunnel_conn;
    } else {
        proven_net_addr_t addrs[8];
        proven_size_t addr_count = 0;
        err = proven_net_resolve(opts->host, opts->port, addrs, 8u, &addr_count);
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
            uint32_t per_ms = (addr_count > 1u) ? (timeout_ms / (uint32_t)addr_count) : timeout_ms;
            if (per_ms < 1000u && timeout_ms >= 1000u) per_ms = 1000u;
            if (per_ms > timeout_ms || per_ms == 0u) per_ms = timeout_ms;
            proven_net_deadline_t addr_dl = proven_net_deadline_in(per_ms);
            if (addr_dl > until) addr_dl = until;
            conn_err = proven_net_connect(addrs[i], addr_dl, &out->tcp);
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
        transport = proven_net_conn_transport(&out->tcp);
    }

    proven_cert_store_t *store = nullptr;
    proven_tls_config_t *tls_cfg = nullptr;
    if (opts->use_tls) {
        err = proven_cert_store_create(alloc, &store);
        if (!proven_is_ok(err)) {
            rs_close_plain(out);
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
            rs_close_plain(out);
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
            rs_close_plain(out);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_CONFIG, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }

        proven_u8str_view_t sni = opts->tls_hostname.size > 0 ? opts->tls_hostname : opts->host;
        proven_transport_t tls_transport = { 0 };
        err = proven_tls_transport_client(transport, tls_cfg, sni, nullptr, until, &tls_transport);
        if (!proven_is_ok(err)) {
            proven_tls_config_destroy(tls_cfg);
            proven_cert_store_destroy(store);
            rs_close_plain(out);
            rs_diag_fail(diag, RS_SPICE_STAGE_TLS_HANDSHAKE, err, RS_SPICE_LINK_ERR_ERROR);
            return err;
        }
        transport = tls_transport;
    }

    rs_spice_handshake_opts_t hs = {
        .password = opts->password,
        .username = opts->username,
        .connection_id = opts->connection_id,
        .channel_type = opts->channel_type,
        .channel_id = opts->channel_id,
        .channel_caps = opts->channel_caps,
        .max_msg_bytes = opts->max_msg_bytes,
        .diag = diag,
        .alloc = alloc,
        .host = (opts->tls_hostname.size > 0u) ? opts->tls_hostname : opts->host,
        .auth_mode = opts->auth_mode,
        .use_tls = opts->use_tls,
        .allow_insecure_sasl_plain = opts->allow_insecure_sasl_plain,
        .sasl_provider = opts->sasl_provider,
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
