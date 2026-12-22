/* SPDX-License-Identifier: MIT */
#include "rs_spice_conn.h"

#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

const char *rs_spice_channel_name(uint8_t ch_type) {
    switch (ch_type) {
    case RS_SPICE_CH_MAIN:      return "Main";
    case RS_SPICE_CH_DISPLAY:   return "Display";
    case RS_SPICE_CH_INPUTS:    return "Inputs";
    case RS_SPICE_CH_CURSOR:    return "Cursor";
    case RS_SPICE_CH_PLAYBACK:  return "Playback";
    case RS_SPICE_CH_RECORD:    return "Record";
    case RS_SPICE_CH_TUNNEL:    return "Tunnel";
    case RS_SPICE_CH_SMARTCARD: return "Smartcard";
    case RS_SPICE_CH_USBREDIR:  return "USBRedir";
    case RS_SPICE_CH_PORT:      return "Port";
    case RS_SPICE_CH_WEBDAV:    return "WebDAV";
    default:                    return "Channel";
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
    case RS_SPICE_STAGE_SASL_MECHLIST: return "sasl_mechlist";
    case RS_SPICE_STAGE_SASL_START:    return "sasl_start";
    case RS_SPICE_STAGE_SASL_STEP:     return "sasl_step";
    case RS_SPICE_STAGE_SASL_LAYER:    return "sasl_layer";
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
        case RS_SPICE_MSG_DISPLAY_STREAM_ACTIVATE_REPORT: return "DISPLAY_STREAM_ACTIVATE_REPORT";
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
        case RS_SPICE_MSG_INPUTS_INIT:             return "INPUTS_INIT";
        case RS_SPICE_MSG_INPUTS_KEY_MODIFIERS:    return "INPUTS_KEY_MODIFIERS";
        case RS_SPICE_MSG_INPUTS_MOUSE_MOTION_ACK: return "INPUTS_MOUSE_MOTION_ACK";
        default: break;
        }
        break;
    case RS_SPICE_CH_PLAYBACK:
        switch (msg_type) {
        case RS_SPICE_MSG_PLAYBACK_DATA:    return "PLAYBACK_DATA";
        case RS_SPICE_MSG_PLAYBACK_MODE:    return "PLAYBACK_MODE";
        case RS_SPICE_MSG_PLAYBACK_START:   return "PLAYBACK_START";
        case RS_SPICE_MSG_PLAYBACK_STOP:    return "PLAYBACK_STOP";
        case RS_SPICE_MSG_PLAYBACK_VOLUME:  return "PLAYBACK_VOLUME";
        case RS_SPICE_MSG_PLAYBACK_MUTE:    return "PLAYBACK_MUTE";
        case RS_SPICE_MSG_PLAYBACK_LATENCY: return "PLAYBACK_LATENCY";
        default: break;
        }
        break;
    case RS_SPICE_CH_RECORD:
        switch (msg_type) {
        case RS_SPICE_MSG_RECORD_START:  return "RECORD_START";
        case RS_SPICE_MSG_RECORD_STOP:   return "RECORD_STOP";
        case RS_SPICE_MSG_RECORD_VOLUME: return "RECORD_VOLUME";
        case RS_SPICE_MSG_RECORD_MUTE:   return "RECORD_MUTE";
        default: break;
        }
        break;
    case RS_SPICE_CH_SMARTCARD:
        if (msg_type == RS_SPICE_MSG_SMARTCARD_DATA) return "SMARTCARD_DATA";
        break;
    case RS_SPICE_CH_USBREDIR:
        if (msg_type == RS_SPICE_MSG_SPICEVMC_DATA) return "SPICEVMC_DATA";
        if (msg_type == RS_SPICE_MSG_SPICEVMC_COMPRESSED_DATA) return "SPICEVMC_COMPRESSED_DATA";
        break;
    case RS_SPICE_CH_PORT:
    case RS_SPICE_CH_WEBDAV:
        switch (msg_type) {
        case RS_SPICE_MSG_SPICEVMC_DATA:            return "SPICEVMC_DATA";
        case RS_SPICE_MSG_SPICEVMC_COMPRESSED_DATA: return "SPICEVMC_COMPRESSED_DATA";
        case RS_SPICE_MSG_PORT_INIT:                return "PORT_INIT";
        case RS_SPICE_MSG_PORT_EVENT:               return "PORT_EVENT";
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
                       diag->peer_minor < RS_SPICE_VERSION_MINOR) {
                snprintf(detail, sizeof(detail),
                         "SPICE protocol version mismatch (server version %u.%u, expected %u.%u+)",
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
                         "server does not support requested SPICE/SASL authentication (common_caps=0x%x)",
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
            if (diag->sasl_mech[0] != '\0') {
                snprintf(detail, sizeof(detail),
                         "SASL (%s) credentials or password rejected (SpiceLinkErr=PERMISSION_DENIED)",
                         diag->sasl_mech);
            } else {
                snprintf(detail, sizeof(detail),
                         "wrong SPICE password or ticket rejected (SpiceLinkErr=PERMISSION_DENIED)");
            }
        } else if (diag->link_err != RS_SPICE_LINK_ERR_OK) {
            snprintf(detail, sizeof(detail),
                     "authentication rejected by server (SpiceLinkErr=%s (%u))",
                     rs_spice_link_err_name(diag->link_err), (unsigned)diag->link_err);
        } else {
            snprintf(detail, sizeof(detail),
                     "failed reading authentication result (%s)", proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_SASL_MECHLIST:
        snprintf(detail, sizeof(detail),
                 "failed reading server SASL mechanism list (%s)", proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_SASL_START:
        if (diag->err == PROVEN_ERR_UNSUPPORTED) {
            snprintf(detail, sizeof(detail),
                     "no mutually supported SASL mechanism (Kerberos requires domain/SPN spice/%s; PLAIN requires Verify TLS)",
                     tgt_host);
        } else {
            snprintf(detail, sizeof(detail),
                     "SASL (%s) client initialization failed for spice/%s (%s)",
                     diag->sasl_mech[0] != '\0' ? diag->sasl_mech : "auto",
                     tgt_host,
                     proven_err_message(diag->err));
        }
        break;

    case RS_SPICE_STAGE_SASL_STEP:
        snprintf(detail, sizeof(detail),
                 "SASL (%s) authentication step failed for spice/%s (%s)",
                 diag->sasl_mech[0] != '\0' ? diag->sasl_mech : "SASL",
                 tgt_host,
                 proven_err_message(diag->err));
        break;

    case RS_SPICE_STAGE_SASL_LAYER:
        snprintf(detail, sizeof(detail),
                 "SASL (%s) security layer setup failed (%s)",
                 diag->sasl_mech[0] != '\0' ? diag->sasl_mech : "SASL",
                 proven_err_message(diag->err));
        break;

    default:
        snprintf(detail, sizeof(detail), "%s", proven_err_message(diag->err));
        break;
    }

    snprintf(out, out_cap, "[%s] %s:%u (%s): %s [%s]",
             ch_name, tgt_host, (unsigned)port, st_name, detail, err_name);
    out[out_cap - 1u] = '\0';
}
