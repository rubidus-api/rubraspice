/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_PROFILES_H
#define RUBRASPICE_PROFILES_H

#include "proven/allocator.h"
#include "proven/types.h"
#include "proven/u8str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_MAX_PROFILES = 32u,
    RS_PROFILE_NAME_CAP = 64u,
    RS_PROFILE_HOST_CAP = 128u,
    RS_PROFILE_CA_CAP = 260u,
    RS_PROFILE_WG_CAP = 2304u,     /* a sealed RS_WG_PLAIN_CAP text with the largest header */
};

typedef struct {
    char     name[RS_PROFILE_NAME_CAP];
    char     host[RS_PROFILE_HOST_CAP];
    uint16_t port;
    bool     use_tls;
    char     ca_path[RS_PROFILE_CA_CAP];
    /* WireGuard tunnel: the canonical .conf text sealed with a password (rs_wg_seal.h, D14),
     * the algorithms named in the value; empty: no tunnel. Never the plain text. */
    char     wg_conf_sealed[RS_PROFILE_WG_CAP];
} rs_profile_t;

typedef struct {
    rs_profile_t items[RS_MAX_PROFILES];
    size_t       count;
} rs_profile_list_t;

void rs_profile_list_init(rs_profile_list_t *list);
proven_err_t rs_profile_validate(const rs_profile_t *p);
proven_err_t rs_profile_list_add_or_update(rs_profile_list_t *list, const rs_profile_t *p);
proven_err_t rs_profile_list_remove(rs_profile_list_t *list, proven_u8str_view_t name);
/* Moves the profile at `from` to place `to`; the ones between shift by one. False: no such place. */
bool rs_profile_list_move(rs_profile_list_t *list, size_t from, size_t to);
const rs_profile_t *rs_profile_list_find(const rs_profile_list_t *list, proven_u8str_view_t name);
/* A free name for a copy of the profile named `src`: "src (copy)", then "src (copy 2)" up to
 * "(copy 99)". `src` is cut at a character boundary (and trailing spaces dropped) so the name fits
 * RS_PROFILE_NAME_CAP. A name is free when no profile in `list` and nothing `taken` reports (may
 * be nullptr) has it, ASCII case ignored. `out` holds RS_PROFILE_NAME_CAP bytes; false: none free. */
bool rs_profile_copy_name(const rs_profile_list_t *list, const char *src,
                          bool (*taken)(void *ctx, proven_u8str_view_t name), void *ctx,
                          char out[RS_PROFILE_NAME_CAP]);

proven_err_t rs_profiles_parse(rs_profile_list_t *list, proven_u8str_view_t text);
/* Appends one profile's section (header and keys, no blank line after); validates it first. */
proven_err_t rs_profile_format_one(const rs_profile_t *p, proven_allocator_t alloc, proven_u8str_t *out);
proven_err_t rs_profiles_format(
    const rs_profile_list_t *list,
    proven_allocator_t alloc,
    proven_u8str_t *out);

[[nodiscard]] proven_err_t rs_profiles_sibling_path(
    proven_u8str_view_t exe_path,
    proven_u8str_view_t ini_name,
    char *out,
    size_t out_cap);

#endif /* RUBRASPICE_PROFILES_H */
