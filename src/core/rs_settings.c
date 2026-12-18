/* SPDX-License-Identifier: MIT */
#include "rs_settings.h"

#include "proven.h"

#include <stdio.h>
#include <string.h>

static bool rs_parse_bool_strict(proven_u8str_view_t v, bool *out_val) {
    if (proven_u8str_view_eq(v, PROVEN_LIT("1")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("true")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("yes")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("on")) != 0) {
        *out_val = true;
        return true;
    }
    if (proven_u8str_view_eq(v, PROVEN_LIT("0")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("false")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("no")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("off")) != 0) {
        *out_val = false;
        return true;
    }
    return false;
}

static bool rs_parse_bool_view(proven_u8str_view_t v, bool fallback) {
    bool val = fallback;
    (void)rs_parse_bool_strict(v, &val);
    return val;
}

static proven_err_t rs_copy_clean_path(char *dst, size_t cap, proven_u8str_view_t v) {
    if (dst == nullptr || cap == 0u) return PROVEN_ERR_INVALID_ARG;
    if (v.size > 0u && v.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (v.size >= cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    for (size_t i = 0u; i < v.size; ++i) {
        unsigned char ch = (unsigned char)v.ptr[i];
        if (ch < 0x20u || ch == 0x7fu) return PROVEN_ERR_INVALID_FORMAT;
    }
    if (v.size > 0u) {
        memcpy(dst, v.ptr, v.size);
    }
    dst[v.size] = '\0';
    return PROVEN_OK;
}

static proven_err_t rs_copy_section_cstr(char *dst, size_t cap, proven_u8str_view_t v) {
    if (dst == nullptr || cap == 0u) return PROVEN_ERR_INVALID_ARG;
    if (v.size > 0u && v.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (v.size >= cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (v.size > 0u && memchr(v.ptr, '\0', v.size) != nullptr) return PROVEN_ERR_INVALID_FORMAT;
    if (v.size > 0u) {
        memcpy(dst, v.ptr, v.size);
    }
    dst[v.size] = '\0';
    return PROVEN_OK;
}

void rs_settings_defaults(rs_global_settings_t *s) {
    if (s == nullptr) return;
    memset(s, 0, sizeof(*s));
    s->default_tls = true;
    s->preferred_compression = RS_SPICE_IMAGE_COMPRESSION_LZ;
    s->toolbar_pinned = true;
    s->toolbar_handle = true;
    s->toolbar_handle_edge = RS_TB_EDGE_TOP;
    s->toolbar_handle_pos = RS_TB_HANDLE_POS_MAX / 2u;
    s->scale_mode = RS_SCALE_FIT;
    s->auto_capture_fullscreen = true;
    s->capture_on_connect = false;
    s->clipboard_mode = RS_CLIP_BIDIRECTIONAL;
    s->file_xfer_enabled = true;
    s->download_policy = RS_DL_POLICY_ASK;
    s->download_dir[0] = '\0';
    s->force_resolution = false;
    s->forced_width = 1920u;
    s->forced_height = 1080u;
    s->hidpi_sync = RS_HIDPI_SYNC_LOGICAL;
    s->renderer = RS_RENDERER_AUTO;
    s->audio_playback_enabled = true;
    s->audio_record_enabled = false;
    s->webdav_enabled = false;
    s->webdav_readonly = true;
    s->webdav_share_dir[0] = '\0';
    s->smartcard_enabled = false;
    s->log_auto_open_on_error = true;
    s->log_verbose = false;
}

static void rs_sanitize_dir_buf(char *buf, size_t cap) {
    if (buf == nullptr || cap == 0u) return;
    buf[cap - 1u] = '\0';
    size_t w = 0u;
    for (size_t i = 0u; buf[i] != '\0'; ++i) {
        unsigned char ch = (unsigned char)buf[i];
        if (ch >= 0x20u && ch != 0x7fu) {
            if (w == 0u && ch == ' ') continue;
            buf[w++] = (char)ch;
        }
    }
    while (w > 0u && buf[w - 1u] == ' ') {
        --w;
    }
    buf[w] = '\0';
}

const char *rs_tb_edge_name(rs_tb_edge_t e) {
    switch (e) {
    case RS_TB_EDGE_RIGHT: return "right";
    case RS_TB_EDGE_BOTTOM: return "bottom";
    case RS_TB_EDGE_LEFT: return "left";
    case RS_TB_EDGE_TOP:
    default: return "top";
    }
}

void rs_settings_normalize(rs_global_settings_t *s) {
    if (s == nullptr) return;
    if ((int)s->scale_mode < 0 || (int)s->scale_mode >= RS_SCALE_MODE_COUNT) {
        s->scale_mode = RS_SCALE_FIT;
    }
    if ((int)s->clipboard_mode < 0 || (int)s->clipboard_mode >= RS_CLIP_MODE_COUNT) {
        s->clipboard_mode = RS_CLIP_BIDIRECTIONAL;
    }
    if ((int)s->download_policy < 0 || (int)s->download_policy >= RS_DL_POLICY_COUNT) {
        s->download_policy = RS_DL_POLICY_ASK;
    }
    if ((unsigned)s->hidpi_sync >= (unsigned)RS_HIDPI_SYNC_COUNT) {
        s->hidpi_sync = RS_HIDPI_SYNC_LOGICAL;
    }
    if ((unsigned)s->renderer >= (unsigned)RS_RENDERER_COUNT) {
        s->renderer = RS_RENDERER_AUTO;
    }
    switch (s->preferred_compression) {
    case RS_SPICE_IMAGE_COMPRESSION_OFF:
    case RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ:
    case RS_SPICE_IMAGE_COMPRESSION_AUTO_LZ:
    case RS_SPICE_IMAGE_COMPRESSION_QUIC:
    case RS_SPICE_IMAGE_COMPRESSION_GLZ:
    case RS_SPICE_IMAGE_COMPRESSION_LZ:
    case RS_SPICE_IMAGE_COMPRESSION_LZ4:
        break;
    default:
        s->preferred_compression = RS_SPICE_IMAGE_COMPRESSION_LZ;
        break;
    }
    if ((unsigned)s->toolbar_handle_edge >= (unsigned)RS_TB_EDGE_COUNT) s->toolbar_handle_edge = RS_TB_EDGE_TOP;
    if (s->toolbar_handle_pos > RS_TB_HANDLE_POS_MAX) s->toolbar_handle_pos = RS_TB_HANDLE_POS_MAX;
    if (s->forced_width == 0u) s->forced_width = 1920u;
    if (s->forced_height == 0u) s->forced_height = 1080u;
    if (s->forced_width < RS_FORCED_W_MIN) s->forced_width = RS_FORCED_W_MIN;
    if (s->forced_width > RS_FORCED_W_MAX) s->forced_width = RS_FORCED_W_MAX;
    if (s->forced_height < RS_FORCED_H_MIN) s->forced_height = RS_FORCED_H_MIN;
    if (s->forced_height > RS_FORCED_H_MAX) s->forced_height = RS_FORCED_H_MAX;

    rs_sanitize_dir_buf(s->download_dir, sizeof(s->download_dir));
    rs_sanitize_dir_buf(s->webdav_share_dir, sizeof(s->webdav_share_dir));
}

const char *rs_scale_mode_name(rs_scale_mode_t mode) {
    switch (mode) {
    case RS_SCALE_FIT:         return "fit";
    case RS_SCALE_ONE_TO_ONE:  return "1:1";
    case RS_SCALE_STRETCH:     return "stretch";
    case RS_SCALE_INTEGER:     return "integer";
    case RS_SCALE_AUTO_RESIZE: return "auto_resize";
    default:                   return "fit";
    }
}

rs_scale_mode_t rs_scale_mode_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("1:1")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("one_to_one")) != 0) {
        return RS_SCALE_ONE_TO_ONE;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("stretch")) != 0) {
        return RS_SCALE_STRETCH;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("integer")) != 0) {
        return RS_SCALE_INTEGER;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("auto_resize")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("auto")) != 0) {
        return RS_SCALE_AUTO_RESIZE;
    }
    return RS_SCALE_FIT;
}

const char *rs_clipboard_mode_name(rs_clipboard_mode_t mode) {
    switch (mode) {
    case RS_CLIP_BIDIRECTIONAL:  return "bidirectional";
    case RS_CLIP_HOST_TO_GUEST:  return "host_to_guest";
    case RS_CLIP_GUEST_TO_HOST:  return "guest_to_host";
    case RS_CLIP_OFF:            return "off";
    default:                     return "bidirectional";
    }
}

rs_clipboard_mode_t rs_clipboard_mode_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("host_to_guest")) != 0) {
        return RS_CLIP_HOST_TO_GUEST;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("guest_to_host")) != 0) {
        return RS_CLIP_GUEST_TO_HOST;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("off")) != 0) {
        return RS_CLIP_OFF;
    }
    return RS_CLIP_BIDIRECTIONAL;
}

const char *rs_download_policy_name(rs_download_policy_t pol) {
    switch (pol) {
    case RS_DL_POLICY_OFF:  return "off";
    case RS_DL_POLICY_ASK:  return "ask";
    case RS_DL_POLICY_AUTO: return "auto";
    default:                return "ask";
    }
}

rs_download_policy_t rs_download_policy_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("off")) != 0 ||
        proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("disabled")) != 0) {
        return RS_DL_POLICY_OFF;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("auto")) != 0) {
        return RS_DL_POLICY_AUTO;
    }
    return RS_DL_POLICY_ASK;
}

const char *rs_compression_name(rs_spice_image_compression_t comp) {
    switch (comp) {
    case RS_SPICE_IMAGE_COMPRESSION_OFF:      return "off";
    case RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ: return "auto_glz";
    case RS_SPICE_IMAGE_COMPRESSION_AUTO_LZ:  return "auto_lz";
    case RS_SPICE_IMAGE_COMPRESSION_QUIC:     return "quic";
    case RS_SPICE_IMAGE_COMPRESSION_GLZ:      return "glz";
    case RS_SPICE_IMAGE_COMPRESSION_LZ:       return "lz";
    case RS_SPICE_IMAGE_COMPRESSION_LZ4:      return "lz4";
    default:                                  return "lz";
    }
}

rs_spice_image_compression_t rs_compression_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("off")) != 0) return RS_SPICE_IMAGE_COMPRESSION_OFF;
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("auto_glz")) != 0) return RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ;
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("auto_lz")) != 0) return RS_SPICE_IMAGE_COMPRESSION_AUTO_LZ;
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("quic")) != 0) return RS_SPICE_IMAGE_COMPRESSION_QUIC;
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("glz")) != 0) return RS_SPICE_IMAGE_COMPRESSION_GLZ;
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("lz4")) != 0) return RS_SPICE_IMAGE_COMPRESSION_LZ4;
    return RS_SPICE_IMAGE_COMPRESSION_LZ;
}

const char *rs_hidpi_sync_name(rs_hidpi_sync_t mode) {
    switch (mode) {
    case RS_HIDPI_SYNC_LOGICAL:      return "logical";
    case RS_HIDPI_SYNC_GUEST_NATIVE: return "guest_native";
    case RS_HIDPI_SYNC_CLIENT_ONLY:  return "client_only";
    default:                         return "logical";
    }
}

rs_hidpi_sync_t rs_hidpi_sync_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("guest_native")) != 0) {
        return RS_HIDPI_SYNC_GUEST_NATIVE;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("client_only")) != 0) {
        return RS_HIDPI_SYNC_CLIENT_ONLY;
    }
    return RS_HIDPI_SYNC_LOGICAL;
}

const char *rs_renderer_mode_name(rs_renderer_mode_t mode) {
    switch (mode) {
    case RS_RENDERER_D3D11: return "d3d11";
    case RS_RENDERER_GDI:   return "gdi";
    case RS_RENDERER_AUTO:
    default:                return "auto";
    }
}

rs_renderer_mode_t rs_renderer_mode_parse(proven_u8str_view_t v) {
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("d3d11")) != 0) {
        return RS_RENDERER_D3D11;
    }
    if (proven_u8str_view_eq_ascii_ci(v, PROVEN_LIT("gdi")) != 0) {
        return RS_RENDERER_GDI;
    }
    return RS_RENDERER_AUTO;
}

static proven_err_t rs_apply_setting_kv(
    rs_global_settings_t *s,
    proven_u8str_view_t key,
    proven_u8str_view_t val) {
    if (s == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("default_tls")) != 0) {
        s->default_tls = rs_parse_bool_view(val, s->default_tls);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("preferred_compression")) != 0) {
        s->preferred_compression = rs_compression_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("toolbar_pinned")) != 0) {
        s->toolbar_pinned = rs_parse_bool_view(val, s->toolbar_pinned);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("keep_aspect")) != 0) {
        s->keep_aspect = rs_parse_bool_view(val, s->keep_aspect);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("toolbar_handle")) != 0) {
        s->toolbar_handle = rs_parse_bool_view(val, s->toolbar_handle);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("toolbar_handle_edge")) != 0) {
        for (int e = 0; e < (int)RS_TB_EDGE_COUNT; ++e) {
            if (proven_u8str_view_eq_ascii_ci(val, proven_u8str_view_from_cstr(rs_tb_edge_name((rs_tb_edge_t)e))) != 0) {
                s->toolbar_handle_edge = (rs_tb_edge_t)e;
            }
        }
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("toolbar_handle_pos")) != 0) {
        proven_u32 u = 0u;
        if (proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &u))) {
            s->toolbar_handle_pos = u > RS_TB_HANDLE_POS_MAX ? RS_TB_HANDLE_POS_MAX : u;
        }
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("scale_mode")) != 0) {
        s->scale_mode = rs_scale_mode_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("auto_capture_fullscreen")) != 0) {
        s->auto_capture_fullscreen = rs_parse_bool_view(val, s->auto_capture_fullscreen);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("capture_on_connect")) != 0) {
        s->capture_on_connect = rs_parse_bool_view(val, s->capture_on_connect);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("clipboard_mode")) != 0) {
        s->clipboard_mode = rs_clipboard_mode_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("file_xfer_enabled")) != 0) {
        s->file_xfer_enabled = rs_parse_bool_view(val, s->file_xfer_enabled);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("download_policy")) != 0) {
        s->download_policy = rs_download_policy_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("download_dir")) != 0) {
        return rs_copy_clean_path(s->download_dir, sizeof(s->download_dir), val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("force_resolution")) != 0) {
        s->force_resolution = rs_parse_bool_view(val, s->force_resolution);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("forced_width")) != 0) {
        proven_u32 u = 0u;
        if (!proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &u))) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        s->forced_width = u;
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("forced_height")) != 0) {
        proven_u32 u = 0u;
        if (!proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &u))) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        s->forced_height = u;
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("hidpi_sync")) != 0) {
        s->hidpi_sync = rs_hidpi_sync_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("renderer")) != 0) {
        s->renderer = rs_renderer_mode_parse(val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("audio_playback")) != 0) {
        s->audio_playback_enabled = rs_parse_bool_view(val, s->audio_playback_enabled);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("audio_record")) != 0) {
        s->audio_record_enabled = rs_parse_bool_view(val, s->audio_record_enabled);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("webdav_enabled")) != 0) {
        s->webdav_enabled = rs_parse_bool_view(val, s->webdav_enabled);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("webdav_readonly")) != 0) {
        s->webdav_readonly = rs_parse_bool_view(val, s->webdav_readonly);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("webdav_share_dir")) != 0) {
        return rs_copy_clean_path(s->webdav_share_dir, sizeof(s->webdav_share_dir), val);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("smartcard_enabled")) != 0) {
        s->smartcard_enabled = rs_parse_bool_view(val, s->smartcard_enabled);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("log_auto_open_on_error")) != 0) {
        s->log_auto_open_on_error = rs_parse_bool_view(val, s->log_auto_open_on_error);
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("log_verbose")) != 0) {
        s->log_verbose = rs_parse_bool_view(val, s->log_verbose);
    }
    return PROVEN_OK;
}

proven_err_t rs_config_parse(
    rs_profile_list_t *profiles,
    rs_global_settings_t *settings,
    proven_u8str_view_t text) {
    if (profiles == nullptr || settings == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (text.size > 0u && text.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (text.size > 0u && memchr(text.ptr, '\0', text.size) != nullptr) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    if (text.size >= 3u &&
        text.ptr[0] == 0xefu && text.ptr[1] == 0xbbu && text.ptr[2] == 0xbfu) {
        text = proven_u8str_view_slice(text, 3u, text.size - 3u);
    }

    rs_profile_list_t tmp_profiles;
    rs_global_settings_t tmp_settings;
    rs_profile_list_init(&tmp_profiles);
    rs_settings_defaults(&tmp_settings);

    if (text.size == 0u) {
        *profiles = tmp_profiles;
        *settings = tmp_settings;
        return PROVEN_OK;
    }

    enum { SEC_NONE = 0, SEC_SETTINGS = 1, SEC_PROFILE = 2 } sec = SEC_NONE;
    rs_profile_t cur = { 0 };
    cur.use_tls = true;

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
            if (sec == SEC_PROFILE) {
                proven_err_t err = rs_profile_list_add_or_update(&tmp_profiles, &cur);
                if (!proven_is_ok(err)) return err;
            }
            memset(&cur, 0, sizeof(cur));
            cur.use_tls = true;
            proven_u8str_view_t sec_name = proven_u8str_view_trim(
                proven_u8str_view_slice(line, 1u, line.size - 2u));
            if (proven_u8str_view_eq_ascii_ci(sec_name, PROVEN_LIT("settings")) != 0) {
                sec = SEC_SETTINGS;
            } else {
                proven_err_t err = rs_copy_section_cstr(cur.name, sizeof(cur.name), sec_name);
                if (!proven_is_ok(err)) return PROVEN_ERR_INVALID_FORMAT;
                sec = SEC_PROFILE;
            }
            continue;
        }

        if (sec == SEC_NONE) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_size_t eq_idx = proven_u8str_view_find(line, 0u, PROVEN_LIT("="));
        if (eq_idx == PROVEN_INDEX_NOT_FOUND) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_u8str_view_t key = proven_u8str_view_trim(
            proven_u8str_view_slice(line, 0u, eq_idx));
        if (key.size == 0u) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        proven_u8str_view_t val = proven_u8str_view_trim(
            proven_u8str_view_slice(line, eq_idx + 1u, line.size - (eq_idx + 1u)));

        if (sec == SEC_SETTINGS) {
            proven_err_t err = rs_apply_setting_kv(&tmp_settings, key, val);
            if (!proven_is_ok(err)) return err;
        } else {
            if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("host")) != 0) {
                if (!proven_is_ok(rs_copy_section_cstr(cur.host, sizeof(cur.host), val))) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
            } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("port")) != 0) {
                proven_u32 port_u32 = 0u;
                if (!proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &port_u32)) ||
                    port_u32 == 0u || port_u32 > 65535u) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
                cur.port = (uint16_t)port_u32;
            } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("tls")) != 0) {
                bool tls_v = true;
                if (!rs_parse_bool_strict(val, &tls_v)) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
                cur.use_tls = tls_v;
            } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("ca_path")) != 0) {
                if (!proven_is_ok(rs_copy_section_cstr(cur.ca_path, sizeof(cur.ca_path), val))) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
            } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("wg_conf_sealed")) != 0) {
                if (!proven_is_ok(rs_copy_section_cstr(cur.wg_conf_sealed, sizeof(cur.wg_conf_sealed), val))) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
            }
        }
    }

    if (sec == SEC_PROFILE) {
        proven_err_t err = rs_profile_list_add_or_update(&tmp_profiles, &cur);
        if (!proven_is_ok(err)) return err;
    }
    rs_settings_normalize(&tmp_settings);
    *profiles = tmp_profiles;
    *settings = tmp_settings;
    return PROVEN_OK;
}

static proven_err_t rs_cfg_append_kv(
    proven_allocator_t alloc,
    proven_u8str_t *out,
    const char *key,
    const char *val) {
    proven_err_t err = proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(key));
    if (!proven_is_ok(err)) return err;
    err = proven_u8str_append_grow(alloc, out, PROVEN_LIT("="));
    if (!proven_is_ok(err)) return err;
    err = proven_u8str_append_grow(alloc, out, proven_u8str_view_from_cstr(val));
    if (!proven_is_ok(err)) return err;
    return proven_u8str_append_grow(alloc, out, PROVEN_LIT("\n"));
}

proven_err_t rs_config_format(
    const rs_profile_list_t *profiles,
    const rs_global_settings_t *settings,
    proven_allocator_t alloc,
    proven_u8str_t *out) {
    if (profiles == nullptr || settings == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    rs_global_settings_t norm = *settings;
    rs_settings_normalize(&norm);

    proven_result_u8str_t created = proven_u8str_create(alloc, 512u);
    if (!proven_is_ok(created.err)) return created.err;
    proven_u8str_t s = created.value;

    char w_buf[16];
    char h_buf[16];
    char tbp_buf[16];
    snprintf(tbp_buf, sizeof(tbp_buf), "%u", (unsigned)norm.toolbar_handle_pos);
    snprintf(w_buf, sizeof(w_buf), "%u", (unsigned)norm.forced_width);
    snprintf(h_buf, sizeof(h_buf), "%u", (unsigned)norm.forced_height);

    proven_err_t err = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("[settings]\n"));
    if (!proven_is_ok(err) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "default_tls", norm.default_tls ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "preferred_compression", rs_compression_name(norm.preferred_compression))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_pinned", norm.toolbar_pinned ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_handle", norm.toolbar_handle ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "keep_aspect", norm.keep_aspect ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_handle_edge", rs_tb_edge_name(norm.toolbar_handle_edge))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_handle_pos", tbp_buf)) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "scale_mode", rs_scale_mode_name(norm.scale_mode))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "auto_capture_fullscreen", norm.auto_capture_fullscreen ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "capture_on_connect", norm.capture_on_connect ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "clipboard_mode", rs_clipboard_mode_name(norm.clipboard_mode))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "file_xfer_enabled", norm.file_xfer_enabled ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "download_policy", rs_download_policy_name(norm.download_policy))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "download_dir", norm.download_dir)) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "force_resolution", norm.force_resolution ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "forced_width", w_buf)) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "forced_height", h_buf)) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "hidpi_sync", rs_hidpi_sync_name(norm.hidpi_sync))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "renderer", rs_renderer_mode_name(norm.renderer))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "audio_playback", norm.audio_playback_enabled ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "audio_record", norm.audio_record_enabled ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "webdav_enabled", norm.webdav_enabled ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "webdav_readonly", norm.webdav_readonly ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "webdav_share_dir", norm.webdav_share_dir)) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "smartcard_enabled", norm.smartcard_enabled ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "log_auto_open_on_error", norm.log_auto_open_on_error ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "log_verbose", norm.log_verbose ? "1" : "0")) ||
        !proven_is_ok(err = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("\n")))) {
        proven_u8str_destroy(alloc, &s);
        return err;
    }

    proven_u8str_t prof_text = { 0 };
    err = rs_profiles_format(profiles, alloc, &prof_text);
    if (!proven_is_ok(err)) {
        proven_u8str_destroy(alloc, &s);
        return err;
    }
    err = proven_u8str_append_grow(alloc, &s, proven_u8str_as_view(&prof_text));
    proven_u8str_destroy(alloc, &prof_text);
    if (!proven_is_ok(err)) {
        proven_u8str_destroy(alloc, &s);
        return err;
    }

    *out = s;
    return PROVEN_OK;
}
