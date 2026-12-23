/* SPDX-License-Identifier: MIT */
/* rs_dns: the one DNS question a tunnelled profile asks: the IPv4 addresses of its SPICE server's name
 * (R5.5). Messages only, no I/O; rs_tunnel_resolve() carries them over TCP inside the tunnel. */
#ifndef RS_DNS_H
#define RS_DNS_H

#include "proven.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RS_DNS_QUERY_CAP = 12 + 255 + 4, RS_DNS_NAME_MAX = 253 };

/* A host name: labels of letters, digits, '-' and '_', 1..63 long, at most 253 in all, one trailing dot
 * allowed. The last label is not all digits, so a mistyped address is never taken for a name. */
[[nodiscard]] bool rs_dns_name_ok(proven_u8str_view_t name);

/* The question for the A records of `name`, without the TCP length prefix; 0 for a bad name or no room. */
[[nodiscard]] size_t rs_dns_query(proven_u8str_view_t name, uint16_t id, uint8_t *out, size_t cap);

/* The addresses (host order) in the answer to that question, also through CNAMEs. PROVEN_ERR_NOT_FOUND:
 * no such name, or it has no IPv4 address; PROVEN_ERR_IO: the server could not say;
 * PROVEN_ERR_INVALID_FORMAT: not an answer to this question. */
[[nodiscard]] proven_err_t rs_dns_answer(const uint8_t *msg, size_t len, proven_u8str_view_t name, uint16_t id,
                                         uint32_t *ips, size_t cap, size_t *count);

#endif /* RS_DNS_H */
