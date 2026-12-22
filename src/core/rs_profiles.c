/* SPDX-License-Identifier: MIT */
#include "rs_profiles.h"
#include "rs_settings.h"

#include "proven.h"

#include <stdio.h>
#include <string.h>

static bool rs_has_bad_name_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20u || ch == 0x7fu || ch == '[' || ch == ']' || ch == '=') return true;
    }
    return false;
}

static bool rs_has_bad_host_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch <= 0x20u || ch == 0x7fu) return true;
    }
    return false;
}

/* A profile's wg_conf_sealed: the $-separated form (rs_wg_seal.h, D14; a later version's value is
 * kept as is) or the Base64 of the unreleased DPAPI test build. Never spaces, controls or brackets. */
static bool rs_is_sealed_text(const char *s) {
    bool dollar = s[0] == '$';
    for (size_t i = 0; s[i] != '\0'; ++i) {
        char ch = s[i];
        bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                  ch == '+' || ch == '/' || ch == '=' ||
                  (dollar && (ch == '$' || ch == ',' || ch == '-' || ch == '.' || ch == '_'));
        if (!ok) return false;
    }
    return true;
}

static bool rs_has_ctrl_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20u || ch == 0x7fu) return true;
    }
    return false;
}

void rs_profile_list_init(rs_profile_list_t *list) {
    if (list == nullptr) return;
    memset(list, 0, sizeof(*list));
}

proven_err_t rs_profile_validate(const rs_profile_t *p) {
    if (p == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t nlen = strnlen(p->name, sizeof(p->name));
    size_t hlen = strnlen(p->host, sizeof(p->host));
    size_t clen = strnlen(p->ca_path, sizeof(p->ca_path));
    if (nlen == 0u || nlen >= sizeof(p->name) ||
        p->name[0] == ' ' || p->name[nlen - 1u] == ' ' ||
        rs_has_bad_name_char(p->name)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (proven_u8str_view_eq_ascii_ci(
            proven_u8str_view_from_cstr(p->name), PROVEN_LIT("settings")) != 0) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (hlen == 0u || hlen >= sizeof(p->host) || rs_has_bad_host_char(p->host)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (p->port == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (clen >= sizeof(p->ca_path) || rs_has_ctrl_char(p->ca_path) ||
        (clen > 0u && (p->ca_path[0] == ' ' || p->ca_path[clen - 1u] == ' '))) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (strnlen(p->wg_conf_sealed, sizeof(p->wg_conf_sealed)) >= sizeof(p->wg_conf_sealed) ||
        !rs_is_sealed_text(p->wg_conf_sealed)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    return PROVEN_OK;
}

const rs_profile_t *rs_profile_list_find(const rs_profile_list_t *list, proven_u8str_view_t name) {
    if (list == nullptr || list->count > RS_MAX_PROFILES || name.size == 0u || name.ptr == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < list->count; ++i) {
        proven_u8str_view_t item_name = proven_u8str_view_from_cstr(list->items[i].name);
        if (proven_u8str_view_eq(item_name, name) != 0) {
            return &list->items[i];
        }
    }
    return nullptr;
}

bool rs_profile_copy_name(const rs_profile_list_t *list, const char *src,
                          bool (*taken)(void *ctx, proven_u8str_view_t name), void *ctx,
                          char out[RS_PROFILE_NAME_CAP]) {
    if (out != nullptr) out[0] = '\0';
    if (list == nullptr || src == nullptr || out == nullptr || list->count > RS_MAX_PROFILES) return false;
    size_t slen = strnlen(src, RS_PROFILE_NAME_CAP);
    if (slen == 0u || slen >= RS_PROFILE_NAME_CAP) return false;
    for (unsigned n = 1u; n <= 99u; ++n) {
        char suffix[16];
        int sl = (n == 1u) ? snprintf(suffix, sizeof(suffix), " (copy)")
                           : snprintf(suffix, sizeof(suffix), " (copy %u)", n);
        if (sl <= 0 || (size_t)sl >= sizeof(suffix)) return false;
        size_t base = slen;
        if (base + (size_t)sl > RS_PROFILE_NAME_CAP - 1u) base = RS_PROFILE_NAME_CAP - 1u - (size_t)sl;
        while (base > 0u && ((unsigned char)src[base] & 0xc0u) == 0x80u) --base;  /* no split character */
        while (base > 0u && src[base - 1u] == ' ') --base;
        if (base == 0u) return false;
        memcpy(out, src, base);
        memcpy(out + base, suffix, (size_t)sl + 1u);
        proven_u8str_view_t v = proven_u8str_view_from_cstr(out);
        bool used = taken != nullptr && taken(ctx, v);
        for (size_t i = 0u; !used && i < list->count; ++i) {
            used = proven_u8str_view_eq_ascii_ci(proven_u8str_view_from_cstr(list->items[i].name), v) != 0;
        }
        if (!used) return true;
    }
    out[0] = '\0';
    return false;
}

proven_err_t rs_profile_list_add_or_update(rs_profile_list_t *list, const rs_profile_t *p) {
    if (list == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (list->count > RS_MAX_PROFILES) return PROVEN_ERR_INVALID_STATE;
    proven_err_t err = rs_profile_validate(p);
    if (!proven_is_ok(err)) return err;

    proven_u8str_view_t target = proven_u8str_view_from_cstr(p->name);
    for (size_t i = 0; i < list->count; ++i) {
        if (proven_u8str_view_eq(proven_u8str_view_from_cstr(list->items[i].name), target) != 0) {
            list->items[i] = *p;
            return PROVEN_OK;
        }
    }
    if (list->count >= RS_MAX_PROFILES) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    list->items[list->count++] = *p;
    return PROVEN_OK;
}

proven_err_t rs_profile_list_remove(rs_profile_list_t *list, proven_u8str_view_t name) {
    if (list == nullptr || name.size == 0u || name.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (list->count > RS_MAX_PROFILES) return PROVEN_ERR_INVALID_STATE;
    for (size_t i = 0; i < list->count; ++i) {
        if (proven_u8str_view_eq(proven_u8str_view_from_cstr(list->items[i].name), name) != 0) {
            for (size_t j = i + 1u; j < list->count; ++j) {
                list->items[j - 1u] = list->items[j];
            }
            --list->count;
            memset(&list->items[list->count], 0, sizeof(list->items[list->count]));
            return PROVEN_OK;
        }
    }
    return PROVEN_ERR_NOT_FOUND;
}

bool rs_profile_list_move(rs_profile_list_t *list, size_t from, size_t to) {
    if (list == nullptr || list->count > RS_MAX_PROFILES || from >= list->count || to >= list->count) return false;
    rs_profile_t p = list->items[from];
    for (; from < to; ++from) list->items[from] = list->items[from + 1u];
    for (; from > to; --from) list->items[from] = list->items[from - 1u];
    list->items[to] = p;
    return true;
}

proven_err_t rs_profiles_parse(rs_profile_list_t *list, proven_u8str_view_t text) {
    if (list == nullptr) return PROVEN_ERR_INVALID_ARG;
    rs_global_settings_t ignored;
    return rs_config_parse(list, &ignored, text);
}

static proven_err_t rs_append_cstr_line(
    proven_allocator_t alloc,
    proven_u8str_t *out,
    const char *prefix,
    const char *val,
    const char *suffix) {
    proven_err_t err = proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(prefix));
    if (!proven_is_ok(err)) return err;
    err = proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(val));
    if (!proven_is_ok(err)) return err;
    return proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(suffix));
}

proven_err_t rs_profile_format_one(const rs_profile_t *p, proven_allocator_t alloc, proven_u8str_t *out) {
    if (p == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_err_t err = rs_profile_validate(p);
    if (!proven_is_ok(err)) return err;
    char port_buf[16];
    snprintf(port_buf, sizeof(port_buf), "%u", (unsigned)p->port);
    if (!proven_is_ok(err = rs_append_cstr_line(alloc, out, "[", p->name, "]\n")) ||
        !proven_is_ok(err = rs_append_cstr_line(alloc, out, "host=", p->host, "\n")) ||
        !proven_is_ok(err = rs_append_cstr_line(alloc, out, "port=", port_buf, "\n")) ||
        !proven_is_ok(err = rs_append_cstr_line(alloc, out, "tls=", p->use_tls ? "1" : "0", "\n")) ||
        !proven_is_ok(err = rs_append_cstr_line(alloc, out, "ca_path=", p->ca_path, "\n")) ||
        (p->wg_conf_sealed[0] != '\0' &&
         !proven_is_ok(err = rs_append_cstr_line(alloc, out, "wg_conf_sealed=", p->wg_conf_sealed, "\n")))) {
        return err;
    }
    return PROVEN_OK;
}

proven_err_t rs_profiles_format(
    const rs_profile_list_t *list,
    proven_allocator_t alloc,
    proven_u8str_t *out) {
    if (list == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (list->count > RS_MAX_PROFILES) {
        return PROVEN_ERR_INVALID_STATE;
    }
    proven_result_u8str_t created = proven_u8str_create(alloc, 256u);
    if (!proven_is_ok(created.err)) return created.err;
    proven_u8str_t s = created.value;

    for (size_t i = 0; i < list->count; ++i) {
        proven_err_t err = rs_profile_format_one(&list->items[i], alloc, &s);
        if (!proven_is_ok(err) ||
            !proven_is_ok(err = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("\n")))) {
            proven_u8str_destroy(alloc, &s);
            return err;
        }
    }

    *out = s;
    return PROVEN_OK;
}

proven_err_t rs_profiles_sibling_path(
    proven_u8str_view_t exe_path,
    proven_u8str_view_t ini_name,
    char *out,
    size_t out_cap) {
    if (out == nullptr || out_cap == 0u || ini_name.size == 0u || ini_name.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (exe_path.size > 0u && exe_path.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t prefix_len = 0u;
    for (size_t i = exe_path.size; i > 0u; --i) {
        char ch = (char)exe_path.ptr[i - 1u];
        if (ch == '\\' || ch == '/') {
            prefix_len = i;
            break;
        }
    }

    size_t total = 0u;
    if (PROVEN_CKD_ADD(&total, prefix_len, ini_name.size) ||
        PROVEN_CKD_ADD(&total, total, 1u) ||
        total > out_cap) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    if (prefix_len > 0u) {
        memcpy(out, exe_path.ptr, prefix_len);
    }
    memcpy(out + prefix_len, ini_name.ptr, ini_name.size);
    out[prefix_len + ini_name.size] = '\0';
    return PROVEN_OK;
}
