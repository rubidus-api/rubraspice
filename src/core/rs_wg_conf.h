/* SPDX-License-Identifier: MIT */
/* rs_wg_conf: a WireGuard .conf (wg-quick format) for the built-in tunnel (plan wg-tunnel P4, D11).
 *
 * Read: [Interface] PrivateKey, Address, MTU, DNS; one [Peer] PublicKey, PresharedKey, Endpoint,
 * AllowedIPs, PersistentKeepalive. IPv6 entries are skipped (the tunnel is IPv4). Keys that
 * configure the host (ListenPort, Table, PreUp/PostUp/PreDown/PostDown, SaveConfig, FwMark) are
 * ignored and counted: nothing here runs a command or touches routes.
 *
 * Errors name the line and the key, never a value. rs_wg_conf_wipe() clears the keys. */
#ifndef RS_WG_CONF_H
#define RS_WG_CONF_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_WG_KEY_LEN = 32,
    RS_WG_MAX_ALLOWED = 32,
    RS_WG_MAX_DNS = 4,
    RS_WG_HOST_CAP = 128,
    RS_WG_DEFAULT_MTU = 1420,
};

typedef struct { uint32_t ip; uint8_t prefix; } rs_wg_cidr_t;   /* ip in host order */

typedef struct {
    uint8_t private_key[RS_WG_KEY_LEN];
    uint8_t peer_public_key[RS_WG_KEY_LEN];
    uint8_t preshared_key[RS_WG_KEY_LEN];
    bool has_preshared_key;
    rs_wg_cidr_t address;                 /* the tunnel address of this side */
    uint16_t mtu;                         /* RS_WG_DEFAULT_MTU when absent */
    uint32_t dns[RS_WG_MAX_DNS];
    size_t dns_count;
    char endpoint_host[RS_WG_HOST_CAP];   /* a name or an IPv4 literal, without brackets */
    uint16_t endpoint_port;
    rs_wg_cidr_t allowed[RS_WG_MAX_ALLOWED];
    size_t allowed_count;
    uint16_t persistent_keepalive;        /* seconds, 0: off */
    size_t ignored_keys;                  /* host-side keys skipped */
    size_t skipped_ipv6;                  /* IPv6 entries skipped */
} rs_wg_conf_t;

typedef struct {
    size_t line;                          /* 1-based; 0 when the error is about the whole file */
    char key[32];                         /* the key at fault, or the missing one */
} rs_wg_conf_diag_t;

/* PROVEN_ERR_INVALID_FORMAT (bad line, key or value), PROVEN_ERR_NOT_FOUND (a required key
 * missing: PrivateKey, Address, PublicKey, Endpoint, AllowedIPs), PROVEN_ERR_UNSUPPORTED (more
 * than one [Peer], an IPv6-only Address), PROVEN_ERR_LIMIT (too many entries). On error `out`
 * is wiped. `diag` may be null. */
[[nodiscard]] proven_err_t rs_wg_conf_parse(proven_u8str_view_t text, rs_wg_conf_t *out, rs_wg_conf_diag_t *diag);

/* Whether AllowedIPs routes `ip` (host order) into the tunnel. */
[[nodiscard]] bool rs_wg_conf_allows(const rs_wg_conf_t *c, uint32_t ip);

void rs_wg_conf_wipe(rs_wg_conf_t *c);

/* The canonical text of `c` (only the keys read above, no comments), NUL-terminated.
 * PROVEN_ERR_OUT_OF_BOUNDS when it does not fit; the caller wipes `out` after use. */
[[nodiscard]] proven_err_t rs_wg_conf_format(const rs_wg_conf_t *c, char *out, size_t cap, size_t *out_len);

/* Import: parse `text` and seal its canonical form with the password `pw` (rs_wg_seal_pw, D14)
 * into `sealed` (a profile's wg_conf_sealed). Errors as rs_wg_conf_parse and rs_wg_seal_pw. */
[[nodiscard]] proven_err_t rs_wg_conf_seal_pw(proven_allocator_t alloc, proven_u8str_view_t text, proven_mem_view_t pw,
                                              char *sealed, size_t cap, rs_wg_conf_diag_t *diag);

/* Connect: open a profile's wg_conf_sealed with `pw` and parse it. A wrong password is
 * PROVEN_ERR_UNTRUSTED; other errors as rs_wg_open_pw and rs_wg_conf_parse. `out` is wiped on error. */
[[nodiscard]] proven_err_t rs_wg_conf_unseal_pw(proven_allocator_t alloc, const char *sealed, proven_mem_view_t pw,
                                                rs_wg_conf_t *out, rs_wg_conf_diag_t *diag);

#endif /* RS_WG_CONF_H */
