/* SPDX-License-Identifier: MIT */
#include "rs_profiles.h"

#include "proven.h"

#include <stdio.h>
#include <string.h>

static bool rs_has_bad_name_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20u || ch == '[' || ch == ']' || ch == '=') return true;
    }
    return false;
}

static bool rs_has_bad_host_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch <= 0x20u) return true;
    }
    return false;
}

static bool rs_has_ctrl_char(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20u && ch != '\t') return true;
    }
    return false;
}

static proven_err_t rs_copy_view_cstr(char *dst, size_t cap, proven_u8str_view_t v) {
    if (dst == nullptr || cap == 0u) return PROVEN_ERR_INVALID_ARG;
    if (v.size >= cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (v.size > 0u && v.ptr != nullptr) {
        memcpy(dst, v.ptr, v.size);
    }
    dst[v.size] = '\0';
    return PROVEN_OK;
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
    if (nlen == 0u || nlen >= sizeof(p->name) || rs_has_bad_name_char(p->name)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (hlen == 0u || hlen >= sizeof(p->host) || rs_has_bad_host_char(p->host)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (p->port == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (clen >= sizeof(p->ca_path) || rs_has_ctrl_char(p->ca_path)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    return PROVEN_OK;
}

const rs_profile_t *rs_profile_list_find(const rs_profile_list_t *list, proven_u8str_view_t name) {
    if (list == nullptr || name.size == 0u || name.ptr == nullptr) return nullptr;
    for (size_t i = 0; i < list->count; ++i) {
        proven_u8str_view_t item_name = proven_u8str_view_from_cstr(list->items[i].name);
        if (proven_u8str_view_eq(item_name, name) != 0) {
            return &list->items[i];
        }
    }
    return nullptr;
}

proven_err_t rs_profile_list_add_or_update(rs_profile_list_t *list, const rs_profile_t *p) {
    if (list == nullptr) return PROVEN_ERR_INVALID_ARG;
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

proven_err_t rs_profiles_parse(rs_profile_list_t *list, proven_u8str_view_t text) {
    if (list == nullptr) return PROVEN_ERR_INVALID_ARG;
    rs_profile_list_init(list);
    if (text.size == 0u) return PROVEN_OK;
    if (text.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    rs_profile_t cur = { 0 };
    bool has_active = false;
    bool skip_settings = false;

    proven_u8str_view_split_t lines = proven_u8str_view_split(text, PROVEN_LIT("\n"));
    proven_u8str_view_t raw_line = { 0 };
    while (proven_u8str_view_split_next(&lines, &raw_line)) {
        proven_u8str_view_t line = proven_u8str_view_trim(raw_line);
        if (line.size == 0u || line.ptr[0] == '#' || line.ptr[0] == ';') {
            continue;
        }
        if (line.ptr[0] == '[') {
            if (line.ptr[line.size - 1u] != ']') {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            if (has_active) {
                proven_err_t err = rs_profile_list_add_or_update(list, &cur);
                if (!proven_is_ok(err)) return err;
            }
            memset(&cur, 0, sizeof(cur));
            proven_u8str_view_t sec_name = proven_u8str_view_trim(
                proven_u8str_view_slice(line, 1u, line.size - 2u));
            if (proven_u8str_view_eq_ascii_ci(sec_name, PROVEN_LIT("settings")) != 0) {
                has_active = false;
                skip_settings = true;
                continue;
            }
            skip_settings = false;
            proven_err_t err = rs_copy_view_cstr(cur.name, sizeof(cur.name), sec_name);
            if (!proven_is_ok(err)) return PROVEN_ERR_INVALID_FORMAT;
            has_active = true;
            continue;
        }

        if (skip_settings) {
            continue;
        }
        if (!has_active) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_size_t eq_idx = proven_u8str_view_find(line, 0u, PROVEN_LIT("="));
        if (eq_idx == PROVEN_INDEX_NOT_FOUND) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_u8str_view_t key = proven_u8str_view_trim(
            proven_u8str_view_slice(line, 0u, eq_idx));
        proven_u8str_view_t val = proven_u8str_view_trim(
            proven_u8str_view_slice(line, eq_idx + 1u, line.size - (eq_idx + 1u)));

        if (proven_u8str_view_eq(key, PROVEN_LIT("host")) != 0) {
            if (!proven_is_ok(rs_copy_view_cstr(cur.host, sizeof(cur.host), val))) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
        } else if (proven_u8str_view_eq(key, PROVEN_LIT("port")) != 0) {
            proven_u32 port_u32 = 0u;
            if (!proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &port_u32)) ||
                port_u32 == 0u || port_u32 > 65535u) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            cur.port = (uint16_t)port_u32;
        } else if (proven_u8str_view_eq(key, PROVEN_LIT("tls")) != 0) {
            cur.use_tls = (proven_u8str_view_eq(val, PROVEN_LIT("1")) != 0) ||
                          (proven_u8str_view_eq_ascii_ci(val, PROVEN_LIT("true")) != 0);
        } else if (proven_u8str_view_eq(key, PROVEN_LIT("ca_path")) != 0) {
            if (!proven_is_ok(rs_copy_view_cstr(cur.ca_path, sizeof(cur.ca_path), val))) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
        } else {
            /* Ignore unknown keys (including any stray password= lines). */
        }
    }

    if (has_active) {
        proven_err_t err = rs_profile_list_add_or_update(list, &cur);
        if (!proven_is_ok(err)) return err;
    }
    return PROVEN_OK;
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

proven_err_t rs_profiles_format(
    const rs_profile_list_t *list,
    proven_allocator_t alloc,
    proven_u8str_t *out) {
    if (list == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_result_u8str_t created = proven_u8str_create(alloc, 256u);
    if (!proven_is_ok(created.err)) return created.err;
    proven_u8str_t s = created.value;

    for (size_t i = 0; i < list->count; ++i) {
        const rs_profile_t *p = &list->items[i];
        proven_err_t err = rs_profile_validate(p);
        if (!proven_is_ok(err)) {
            proven_u8str_destroy(alloc, &s);
            return err;
        }
        char port_buf[16];
        snprintf(port_buf, sizeof(port_buf), "%u", (unsigned)p->port);
        if (!proven_is_ok(err = rs_append_cstr_line(alloc, &s, "[", p->name, "]\n")) ||
            !proven_is_ok(err = rs_append_cstr_line(alloc, &s, "host=", p->host, "\n")) ||
            !proven_is_ok(err = rs_append_cstr_line(alloc, &s, "port=", port_buf, "\n")) ||
            !proven_is_ok(err = rs_append_cstr_line(alloc, &s, "tls=", p->use_tls ? "1" : "0", "\n")) ||
            !proven_is_ok(err = rs_append_cstr_line(alloc, &s, "ca_path=", p->ca_path, "\n\n"))) {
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
