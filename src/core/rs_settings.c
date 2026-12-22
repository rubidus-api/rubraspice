/* SPDX-License-Identifier: MIT */
#include "rs_settings.h"

#include "proven.h"

#include <stdio.h>
#include <stdint.h>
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
    } else if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("monitors_one_window")) != 0) {
        s->monitors_one_window = rs_parse_bool_view(val, s->monitors_one_window);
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
    if (profiles->count > RS_MAX_PROFILES) {
        return PROVEN_ERR_INVALID_STATE;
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

    proven_err_t err = PROVEN_OK;
    if (!proven_is_ok(err = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("[settings]\n"))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "default_tls", norm.default_tls ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "preferred_compression", rs_compression_name(norm.preferred_compression))) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_pinned", norm.toolbar_pinned ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "toolbar_handle", norm.toolbar_handle ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "keep_aspect", norm.keep_aspect ? "1" : "0")) ||
        !proven_is_ok(err = rs_cfg_append_kv(alloc, &s, "monitors_one_window", norm.monitors_one_window ? "1" : "0")) ||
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

    for (size_t i = 0u; i < profiles->count; ++i) {
        if (!proven_is_ok(err = rs_profile_format_one(&profiles->items[i], alloc, &s)) ||
            !proven_is_ok(err = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("\n")))) {
            proven_u8str_destroy(alloc, &s);
            return err;
        }
    }
    *out = s;
    return PROVEN_OK;
}

/* ---- ini-lines: the file stays as it is, only changed values are written (R3.14) ---- */

static const char *const k_rs_setting_keys[] = {
    "default_tls", "preferred_compression", "toolbar_pinned", "toolbar_handle", "keep_aspect",
    "toolbar_handle_edge", "toolbar_handle_pos", "scale_mode", "auto_capture_fullscreen",
    "capture_on_connect", "clipboard_mode", "file_xfer_enabled", "download_policy", "download_dir",
    "force_resolution", "forced_width", "forced_height", "hidpi_sync", "renderer", "audio_playback",
    "audio_record", "webdav_enabled", "webdav_readonly", "webdav_share_dir", "smartcard_enabled",
    "log_auto_open_on_error", "log_verbose", "monitors_one_window",
};

static const char *const k_rs_profile_keys[] = { "host", "port", "tls", "ca_path", "wg_conf_sealed" };

/* A key that looks like a secret is never read (a password typed into the file is ignored); its
 * line stays as written, since RubraSpice only rewrites values it owns (owner 2026-12-18, 1b). */
static bool rs_secret_key(proven_u8str_view_t key) {
    static const char *const k_words[] = { "password", "passwd", "pass", "pwd", "ticket", "secret", "token" };
    for (size_t i = 0u; i < sizeof(k_words) / sizeof(k_words[0]); ++i) {
        if (proven_u8str_view_eq_ascii_ci(key, proven_u8str_view_from_cstr(k_words[i])) != 0) return true;
    }
    return false;
}

/* Splits a trimmed line into key and value; false for a comment, a header or a line without a key. */
static bool rs_ini_kv(proven_u8str_view_t line, proven_u8str_view_t *key, proven_u8str_view_t *val) {
    if (line.size == 0u || line.ptr[0] == '#' || line.ptr[0] == ';' || line.ptr[0] == '[') return false;
    proven_size_t eq = proven_u8str_view_find(line, 0u, PROVEN_LIT("="));
    if (eq == PROVEN_INDEX_NOT_FOUND) return false;
    *key = proven_u8str_view_trim(proven_u8str_view_slice(line, 0u, eq));
    *val = proven_u8str_view_trim(proven_u8str_view_slice(line, eq + 1u, line.size - (eq + 1u)));
    return key->size > 0u;
}

static bool rs_ini_header(proven_u8str_view_t line, proven_u8str_view_t *name) {
    if (line.size < 2u || line.ptr[0] != '[' || line.ptr[line.size - 1u] != ']') return false;
    *name = proven_u8str_view_trim(proven_u8str_view_slice(line, 1u, line.size - 2u));
    return true;
}

void rs_config_keep_init(rs_config_keep_t *keep) {
    if (keep == nullptr) return;
    memset(keep, 0, sizeof(*keep));
}

void rs_config_keep_clear(rs_config_keep_t *keep, proven_allocator_t alloc) {
    (void)alloc;
    rs_config_keep_init(keep);
}

static size_t rs_keep_slot(const rs_config_keep_t *keep, size_t nth) {
    for (size_t i = 0u; keep != nullptr && i < keep->count && i < RS_CONFIG_KEEP_MAX; ++i) {
        if (keep->items[i].dropped) continue;
        if (nth == 0u) return i;
        nth -= 1u;
    }
    return SIZE_MAX;
}

size_t rs_config_keep_sections(const rs_config_keep_t *keep) {
    size_t n = 0u;
    for (size_t i = 0u; keep != nullptr && i < keep->count && i < RS_CONFIG_KEEP_MAX; ++i) {
        if (!keep->items[i].dropped) n += 1u;
    }
    return n;
}

const rs_config_kept_t *rs_config_keep_section_at(const rs_config_keep_t *keep, size_t i) {
    size_t slot = rs_keep_slot(keep, i);
    return slot == SIZE_MAX ? nullptr : &keep->items[slot];
}

bool rs_config_keep_has_section(const rs_config_keep_t *keep, proven_u8str_view_t name) {
    for (size_t i = 0u; keep != nullptr && i < keep->count && i < RS_CONFIG_KEEP_MAX; ++i) {
        const rs_config_kept_t *k = &keep->items[i];
        if (!k->dropped && proven_u8str_view_eq_ascii_ci(proven_u8str_view_from_cstr(k->name), name) != 0) {
            return true;
        }
    }
    return false;
}

void rs_config_keep_drop_section(rs_config_keep_t *keep, proven_allocator_t alloc, size_t i) {
    (void)alloc;
    size_t slot = rs_keep_slot(keep, i);
    if (slot != SIZE_MAX) keep->items[slot].dropped = true;
}

typedef enum { RS_SEC_SETTINGS = 0, RS_SEC_PROFILE, RS_SEC_BAD } rs_sec_kind_t;

typedef struct {
    rs_profile_list_t     *profiles;
    rs_config_keep_t      *keep;       /* may be nullptr */
    rs_sec_kind_t         *kinds;      /* per header, may be nullptr */
    size_t                 kinds_cap;
    rs_profile_t           cur;
    bool                   cur_bad;
    proven_u8str_view_t    cur_name;
    size_t                 header;     /* index of the current section's header */
} rs_keep_parse_t;

static void rs_keep_kind(rs_keep_parse_t *st, size_t h, rs_sec_kind_t k) {
    if (st->kinds != nullptr && h < st->kinds_cap) st->kinds[h] = k;
}

/* Ends the current profile section: loads it, or names it as unreadable. */
static proven_err_t rs_keep_end_profile(rs_keep_parse_t *st) {
    if (!st->cur_bad) {
        proven_err_t add = rs_profile_list_add_or_update(st->profiles, &st->cur);
        if (add == PROVEN_ERR_NOMEM) return add;
        st->cur_bad = !proven_is_ok(add);
    }
    rs_keep_kind(st, st->header, st->cur_bad ? RS_SEC_BAD : RS_SEC_PROFILE);
    if (!st->cur_bad || st->keep == nullptr) return PROVEN_OK;
    if (st->keep->count >= RS_CONFIG_KEEP_MAX) {
        st->keep->unlisted += 1u;
        return PROVEN_OK;
    }
    rs_config_kept_t *k = &st->keep->items[st->keep->count++];
    memset(k, 0, sizeof(*k));
    k->section = st->header;
    proven_u8str_view_t name = st->cur_name;
    if (name.size == 0u) {
        k->name_cut = true;
    } else if (name.size < sizeof(k->name)) {
        memcpy(k->name, name.ptr, name.size);
    } else {
        memcpy(k->name, name.ptr, sizeof(k->name) - 1u);
        k->name_cut = true;
    }
    return PROVEN_OK;
}

/* A profile key line: false when the value is refused (the section is then unreadable). */
static bool rs_keep_profile_kv(rs_profile_t *cur, proven_u8str_view_t key, proven_u8str_view_t val) {
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("host")) != 0) {
        return proven_is_ok(rs_copy_section_cstr(cur->host, sizeof(cur->host), val));
    }
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("port")) != 0) {
        proven_u32 port_u32 = 0u;
        if (!proven_is_ok(proven_u8str_view_parse_u32(val, 10u, nullptr, &port_u32)) ||
            port_u32 == 0u || port_u32 > 65535u) {
            return false;
        }
        cur->port = (uint16_t)port_u32;
        return true;
    }
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("tls")) != 0) {
        bool tls_v = true;
        if (!rs_parse_bool_strict(val, &tls_v)) return false;
        cur->use_tls = tls_v;
        return true;
    }
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("ca_path")) != 0) {
        return proven_is_ok(rs_copy_section_cstr(cur->ca_path, sizeof(cur->ca_path), val));
    }
    if (proven_u8str_view_eq_ascii_ci(key, PROVEN_LIT("wg_conf_sealed")) != 0) {
        return proven_is_ok(rs_copy_section_cstr(cur->wg_conf_sealed, sizeof(cur->wg_conf_sealed), val));
    }
    return true;   /* a key this version does not know */
}

static proven_u8str_view_t rs_strip_bom(proven_u8str_view_t *text);

static proven_err_t rs_config_parse_impl(
    rs_profile_list_t *profiles,
    rs_global_settings_t *settings,
    rs_config_keep_t *keep,
    rs_sec_kind_t *kinds,
    size_t kinds_cap,
    proven_u8str_view_t text) {
    if (text.size > 0u && text.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (text.size > 0u && memchr(text.ptr, '\0', text.size) != nullptr) return PROVEN_ERR_INVALID_FORMAT;
    (void)rs_strip_bom(&text);

    rs_profile_list_init(profiles);
    rs_settings_defaults(settings);
    rs_keep_parse_t st = { .profiles = profiles, .keep = keep, .kinds = kinds, .kinds_cap = kinds_cap };
    enum { SEC_NONE = 0, SEC_SETTINGS = 1, SEC_PROFILE = 2 } sec = SEC_NONE;
    size_t headers = 0u;
    proven_err_t err = PROVEN_OK;

    proven_u8str_view_split_t lines = proven_u8str_view_split(text, PROVEN_LIT("\n"));
    proven_u8str_view_t raw_line = { 0 };
    while (proven_is_ok(err) && proven_u8str_view_split_next(&lines, &raw_line)) {
        proven_u8str_view_t line = proven_u8str_view_trim(raw_line);
        proven_u8str_view_t name = { 0 };
        if (rs_ini_header(line, &name)) {
            if (sec == SEC_PROFILE) err = rs_keep_end_profile(&st);
            if (!proven_is_ok(err)) break;
            st.header = headers++;
            if (proven_u8str_view_eq_ascii_ci(name, PROVEN_LIT("settings")) != 0) {
                sec = SEC_SETTINGS;
                rs_keep_kind(&st, st.header, RS_SEC_SETTINGS);
                continue;
            }
            sec = SEC_PROFILE;
            memset(&st.cur, 0, sizeof(st.cur));
            st.cur.use_tls = true;
            st.cur_name = name;
            st.cur_bad = !proven_is_ok(rs_copy_section_cstr(st.cur.name, sizeof(st.cur.name), name));
            continue;
        }
        if (sec == SEC_NONE) continue;
        if (line.size == 0u || line.ptr[0] == '#' || line.ptr[0] == ';') continue;
        if (sec == SEC_PROFILE && st.cur_bad) continue;

        proven_u8str_view_t key = { 0 }, val = { 0 };
        bool kv = rs_ini_kv(line, &key, &val);
        if (kv && rs_secret_key(key)) continue;   /* never read, never written */
        if (sec == SEC_SETTINGS) {
            if (kv) (void)rs_apply_setting_kv(settings, key, val);   /* a refused value keeps the default */
            continue;
        }
        if (!kv || !rs_keep_profile_kv(&st.cur, key, val)) st.cur_bad = true;
    }
    if (proven_is_ok(err) && sec == SEC_PROFILE) err = rs_keep_end_profile(&st);
    if (!proven_is_ok(err)) return err;
    rs_settings_normalize(settings);
    return PROVEN_OK;
}

static proven_u8str_view_t rs_strip_bom(proven_u8str_view_t *text) {
    if (text->size >= 3u && text->ptr[0] == 0xefu && text->ptr[1] == 0xbbu && text->ptr[2] == 0xbfu) {
        proven_u8str_view_t bom = { .ptr = text->ptr, .size = 3u };
        *text = proven_u8str_view_slice(*text, 3u, text->size - 3u);
        return bom;
    }
    return (proven_u8str_view_t){ 0 };
}

proven_err_t rs_config_parse_keep(
    rs_profile_list_t *profiles,
    rs_global_settings_t *settings,
    rs_config_keep_t *keep,
    proven_allocator_t alloc,
    proven_u8str_view_t text) {
    if (profiles == nullptr || settings == nullptr || keep == nullptr || !proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (keep->count != 0u || keep->unlisted != 0u) return PROVEN_ERR_INVALID_STATE;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_profile_list_t), alignof(rs_profile_list_t));
    if (!proven_is_ok(m.err)) return m.err;
    rs_profile_list_t *tmp = (rs_profile_list_t *)m.value.ptr;
    rs_global_settings_t tmp_set;
    proven_err_t err = rs_config_parse_impl(tmp, &tmp_set, keep, nullptr, 0u, text);
    if (proven_is_ok(err)) {
        *profiles = *tmp;
        *settings = tmp_set;
    } else {
        rs_config_keep_init(keep);
    }
    alloc.free_fn(alloc.ctx, m.value.ptr);
    return err;
}

/* ---- rs_config_update ---- */

typedef struct {
    uint32_t off;        /* in the text after a BOM */
    uint32_t len;        /* without the line ending */
    uint32_t sec;        /* 0 before the first header, h + 1 in section h */
    uint32_t val_at;     /* kv: where the value starts in the line */
    uint32_t key_at;     /* kv: the key */
    uint32_t key_len;
    uint32_t ins_head;   /* lines to put after this one (UINT32_MAX none) */
    uint32_t ins_tail;
    uint32_t repl;       /* index of the new value in the insert table (UINT32_MAX none) */
    uint8_t  eol;        /* 0, 1 "\n", 2 "\r\n" */
    bool     header;
    bool     kv;
    bool     drop;
} rs_ln_t;

typedef struct {
    proven_u8str_view_t key;
    proven_u8str_view_t val;
    uint32_t            next;
} rs_ins_t;

enum { RS_INS_CAP = (sizeof(k_rs_setting_keys) / sizeof(k_rs_setting_keys[0])) +
                    (sizeof(k_rs_profile_keys) / sizeof(k_rs_profile_keys[0])) * RS_MAX_PROFILES };

typedef struct {
    proven_u8str_view_t text;
    rs_ln_t            *ln;
    uint32_t            n;
    rs_sec_kind_t      *kinds;
    uint32_t            nh;
    uint32_t           *hline;    /* line index of header h */
    rs_ins_t            ins[RS_INS_CAP];
    uint32_t            nins;
} rs_upd_t;

static proven_u8str_view_t rs_ln_view(const rs_upd_t *u, uint32_t i) {
    return proven_u8str_view_slice(u->text, u->ln[i].off, u->ln[i].len);
}

static proven_u8str_view_t rs_ln_key(const rs_upd_t *u, uint32_t i) {
    return proven_u8str_view_slice(u->text, u->ln[i].key_at, u->ln[i].key_len);
}

static proven_u8str_view_t rs_hname(const rs_upd_t *u, uint32_t h) {
    proven_u8str_view_t name = { 0 };
    (void)rs_ini_header(proven_u8str_view_trim(rs_ln_view(u, u->hline[h])), &name);
    return name;
}

/* The value of `key` in section `name` (nullptr: [settings]) of text rs_config_format wrote. */
static bool rs_fmt_get(proven_u8str_view_t fmt, const char *name, const char *key, proven_u8str_view_t *val) {
    bool in = false;
    proven_u8str_view_split_t it = proven_u8str_view_split(fmt, PROVEN_LIT("\n"));
    proven_u8str_view_t line = { 0 };
    proven_u8str_view_t want = proven_u8str_view_from_cstr(name != nullptr ? name : "settings");
    while (proven_u8str_view_split_next(&it, &line)) {
        proven_u8str_view_t h = { 0 };
        if (rs_ini_header(line, &h)) {
            in = proven_u8str_view_eq(h, want) != 0;
            continue;
        }
        proven_u8str_view_t k = { 0 }, v = { 0 };
        if (in && rs_ini_kv(line, &k, &v) && proven_u8str_view_eq(k, proven_u8str_view_from_cstr(key)) != 0) {
            *val = v;
            return true;
        }
    }
    return false;
}

static proven_err_t rs_upd_insert(rs_upd_t *u, uint32_t after, proven_u8str_view_t key, proven_u8str_view_t val) {
    if (u->nins >= RS_INS_CAP) return PROVEN_ERR_OUT_OF_BOUNDS;
    uint32_t id = u->nins++;
    u->ins[id] = (rs_ins_t){ .key = key, .val = val, .next = UINT32_MAX };
    if (after == UINT32_MAX) return PROVEN_OK;   /* a value for a replaced line */
    if (u->ln[after].ins_head == UINT32_MAX) {
        u->ln[after].ins_head = id;
    } else {
        u->ins[u->ln[after].ins_tail].next = id;
    }
    u->ln[after].ins_tail = id;
    return PROVEN_OK;
}

/* Sets `key` among the lines of the sections `in_sec` accepts: the last line of that key gets
 * the new value, or every line goes when there is no new value, or a line is added after `anchor`. */
static proven_err_t rs_upd_key(
    rs_upd_t *u, bool (*in_sec)(const rs_upd_t *, uint32_t, uint32_t), uint32_t arg,
    const char *key, bool has_new, proven_u8str_view_t nv, uint32_t anchor) {
    proven_u8str_view_t kv = proven_u8str_view_from_cstr(key);
    uint32_t last = UINT32_MAX;
    for (uint32_t i = 0u; i < u->n; ++i) {
        if (!u->ln[i].kv || u->ln[i].drop || !in_sec(u, u->ln[i].sec, arg)) continue;
        if (proven_u8str_view_eq_ascii_ci(rs_ln_key(u, i), kv) == 0) continue;
        if (!has_new) {
            u->ln[i].drop = true;
        } else {
            last = i;
        }
    }
    if (!has_new) return PROVEN_OK;
    if (last != UINT32_MAX) {
        proven_err_t err = rs_upd_insert(u, UINT32_MAX, kv, nv);
        if (proven_is_ok(err)) u->ln[last].repl = u->nins - 1u;
        return err;
    }
    return rs_upd_insert(u, anchor, kv, nv);
}

static bool rs_sec_is_settings(const rs_upd_t *u, uint32_t sec, uint32_t arg) {
    (void)arg;
    return sec > 0u && u->kinds[sec - 1u] == RS_SEC_SETTINGS;
}

static bool rs_sec_is(const rs_upd_t *u, uint32_t sec, uint32_t h) {
    (void)u;
    return sec == h + 1u;
}

/* The last key line of section h (or its header). */
static uint32_t rs_sec_anchor(const rs_upd_t *u, uint32_t h) {
    uint32_t a = u->hline[h];
    for (uint32_t i = a + 1u; i < u->n && u->ln[i].sec == h + 1u; ++i) {
        if (u->ln[i].kv && !u->ln[i].drop) a = i;
    }
    return a;
}

static proven_err_t rs_out_eol_view(proven_allocator_t alloc, proven_u8str_t *out, proven_u8str_view_t eol) {
    return proven_u8str_append_grow(alloc, out, eol);
}

/* Appends rs_config_format-style "\n" text with the file's own line ending. */
static proven_err_t rs_out_lines(proven_allocator_t alloc, proven_u8str_t *out, proven_u8str_view_t text,
                                 proven_u8str_view_t eol) {
    proven_err_t err = PROVEN_OK;
    size_t start = 0u;
    for (size_t i = 0u; proven_is_ok(err) && i < text.size; ++i) {
        if (text.ptr[i] != '\n') continue;
        err = proven_u8str_append_grow(alloc, out, proven_u8str_view_slice(text, start, i - start));
        if (proven_is_ok(err)) err = rs_out_eol_view(alloc, out, eol);
        start = i + 1u;
    }
    return err;
}

/* Before appending a block at the end: the last line gets its ending, and a blank line separates. */
static proven_err_t rs_out_block_gap(proven_allocator_t alloc, proven_u8str_t *out, proven_u8str_view_t eol) {
    proven_u8str_view_t v = proven_u8str_as_view(out);
    proven_err_t err = PROVEN_OK;
    if (v.size == 0u) return err;
    if (v.ptr[v.size - 1u] != '\n') err = rs_out_eol_view(alloc, out, eol);
    v = proven_u8str_as_view(out);
    bool blank = v.size >= 2u && v.ptr[v.size - 1u] == '\n' &&
                 (v.ptr[v.size - 2u] == '\n' ||
                  (v.size >= 3u && v.ptr[v.size - 2u] == '\r' && v.ptr[v.size - 3u] == '\n'));
    if (proven_is_ok(err) && !blank) err = rs_out_eol_view(alloc, out, eol);
    return err;
}

static proven_err_t rs_upd_plan(
    rs_upd_t *u, const rs_profile_list_t *old_p, const rs_profile_list_t *profiles,
    const rs_config_keep_t *keep, proven_u8str_view_t old_fmt, proven_u8str_view_t new_fmt,
    bool *new_settings_needed) {
    proven_err_t err = PROVEN_OK;
    /* Deleted profiles and dropped unreadable sections go, header to next header. */
    for (uint32_t h = 0u; h < u->nh; ++h) {
        bool drop = false;
        if (u->kinds[h] == RS_SEC_PROFILE) {
            drop = rs_profile_list_find(profiles, rs_hname(u, h)) == nullptr;
        } else if (u->kinds[h] == RS_SEC_BAD && keep != nullptr) {
            for (size_t k = 0u; k < keep->count && k < RS_CONFIG_KEEP_MAX; ++k) {
                if (keep->items[k].section == h && keep->items[k].dropped) drop = true;
            }
        }
        if (!drop) continue;
        for (uint32_t i = u->hline[h]; i < u->n && u->ln[i].sec == h + 1u; ++i) u->ln[i].drop = true;
    }
    /* Settings: one key at a time, old formatted value against the new one. */
    uint32_t last_set = UINT32_MAX;
    for (uint32_t h = 0u; h < u->nh; ++h) {
        if (u->kinds[h] == RS_SEC_SETTINGS) last_set = h;
    }
    *new_settings_needed = false;
    for (size_t k = 0u; proven_is_ok(err) && k < sizeof(k_rs_setting_keys) / sizeof(k_rs_setting_keys[0]); ++k) {
        proven_u8str_view_t ov = { 0 }, nv = { 0 };
        bool ho = rs_fmt_get(old_fmt, nullptr, k_rs_setting_keys[k], &ov);
        bool hn = rs_fmt_get(new_fmt, nullptr, k_rs_setting_keys[k], &nv);
        if (ho == hn && (!hn || proven_u8str_view_eq(ov, nv) != 0)) continue;
        if (last_set == UINT32_MAX) {
            *new_settings_needed = true;
            continue;
        }
        err = rs_upd_key(u, rs_sec_is_settings, 0u, k_rs_setting_keys[k], hn, nv, rs_sec_anchor(u, last_set));
    }
    /* Profiles: the last readable section of a name is the one the parser keeps. */
    for (uint32_t h = 0u; proven_is_ok(err) && h < u->nh; ++h) {
        if (u->kinds[h] != RS_SEC_PROFILE || u->ln[u->hline[h]].drop) continue;
        proven_u8str_view_t name = rs_hname(u, h);
        bool later = false;
        for (uint32_t g = h + 1u; g < u->nh && !later; ++g) {
            later = u->kinds[g] == RS_SEC_PROFILE && proven_u8str_view_eq(rs_hname(u, g), name) != 0;
        }
        if (later) continue;
        const rs_profile_t *np = rs_profile_list_find(profiles, name);
        const rs_profile_t *op = rs_profile_list_find(old_p, name);
        if (np == nullptr || op == nullptr) continue;
        for (size_t k = 0u; proven_is_ok(err) && k < sizeof(k_rs_profile_keys) / sizeof(k_rs_profile_keys[0]); ++k) {
            proven_u8str_view_t ov = { 0 }, nv = { 0 };
            bool ho = rs_fmt_get(old_fmt, op->name, k_rs_profile_keys[k], &ov);
            bool hn = rs_fmt_get(new_fmt, np->name, k_rs_profile_keys[k], &nv);
            if (ho == hn && (!hn || proven_u8str_view_eq(ov, nv) != 0)) continue;
            err = rs_upd_key(u, rs_sec_is, h, k_rs_profile_keys[k], hn, nv, rs_sec_anchor(u, h));
        }
    }
    return err;
}

/* Added key lines; the output gets a line ending first if its last line has none. */
static proven_err_t rs_upd_emit_ins(
    const rs_upd_t *u, uint32_t head, proven_u8str_view_t eol, proven_allocator_t alloc, proven_u8str_t *out) {
    proven_err_t err = PROVEN_OK;
    proven_u8str_view_t sofar = proven_u8str_as_view(out);
    if (sofar.size > 0u && sofar.ptr[sofar.size - 1u] != '\n') err = rs_out_eol_view(alloc, out, eol);
    for (uint32_t id = head; proven_is_ok(err) && id != UINT32_MAX; id = u->ins[id].next) {
        if (!proven_is_ok(err = proven_u8str_append_grow(alloc, out, u->ins[id].key)) ||
            !proven_is_ok(err = proven_u8str_append_grow(alloc, out, PROVEN_LIT("="))) ||
            !proven_is_ok(err = proven_u8str_append_grow(alloc, out, u->ins[id].val))) {
            break;
        }
        err = rs_out_eol_view(alloc, out, eol);
    }
    return err;
}

static proven_err_t rs_upd_emit(
    const rs_upd_t *u, proven_u8str_view_t bom, proven_u8str_view_t eol, proven_allocator_t alloc, proven_u8str_t *out) {
    proven_err_t err = PROVEN_OK;
    if (bom.size > 0u) err = proven_u8str_append_grow(alloc, out, bom);
    for (uint32_t i = 0u; proven_is_ok(err) && i < u->n; ++i) {
        const rs_ln_t *l = &u->ln[i];
        if (l->drop) {
            /* Its line goes, but what was to follow it stays: a key cleared in the same save as
             * another key that anchors after it. */
            if (l->ins_head != UINT32_MAX) err = rs_upd_emit_ins(u, l->ins_head, eol, alloc, out);
            continue;
        }
        proven_u8str_view_t line = rs_ln_view(u, i);
        if (l->repl != UINT32_MAX) {
            err = proven_u8str_append_grow(alloc, out, proven_u8str_view_slice(line, 0u, l->val_at));
            if (proven_is_ok(err)) err = proven_u8str_append_grow(alloc, out, u->ins[l->repl].val);
        } else {
            err = proven_u8str_append_grow(alloc, out, line);
        }
        if (proven_is_ok(err) && l->eol > 0u) {
            err = proven_u8str_append_grow(alloc, out, proven_u8str_view_slice(u->text, l->off + l->len, l->eol));
        }
        if (proven_is_ok(err) && l->ins_head != UINT32_MAX) err = rs_upd_emit_ins(u, l->ins_head, eol, alloc, out);
    }
    return err;
}

/* Splits `text` into lines and finds keys, values and headers. */
static proven_err_t rs_upd_scan(rs_upd_t *u, proven_allocator_t alloc) {
    proven_u8str_view_t t = u->text;
    uint32_t n = 0u, nh = 0u;
    for (size_t i = 0u; i < t.size; ++i) {
        if (t.ptr[i] == '\n') n += 1u;
    }
    if (t.size > 0u && t.ptr[t.size - 1u] != '\n') n += 1u;
    size_t bytes = 0u;
    if (PROVEN_CKD_MUL(&bytes, (size_t)(n > 0u ? n : 1u), sizeof(rs_ln_t))) return PROVEN_ERR_OUT_OF_BOUNDS;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, bytes, alignof(rs_ln_t));
    if (!proven_is_ok(m.err)) return m.err;
    u->ln = (rs_ln_t *)m.value.ptr;
    size_t pos = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        size_t end = pos;
        while (end < t.size && t.ptr[end] != '\n') end += 1u;
        rs_ln_t *l = &u->ln[i];
        memset(l, 0, sizeof(*l));
        l->off = (uint32_t)pos;
        l->len = (uint32_t)(end - pos);
        l->eol = end < t.size ? 1u : 0u;
        if (l->eol == 1u && l->len > 0u && t.ptr[end - 1u] == '\r') {
            l->len -= 1u;
            l->eol = 2u;
        }
        l->ins_head = l->ins_tail = l->repl = UINT32_MAX;
        proven_u8str_view_t raw = proven_u8str_view_slice(t, pos, end - pos);
        proven_u8str_view_t line = proven_u8str_view_trim(raw);
        proven_u8str_view_t name = { 0 }, key = { 0 }, val = { 0 };
        if (rs_ini_header(line, &name)) {
            l->header = true;
            nh += 1u;
        } else if (rs_ini_kv(line, &key, &val)) {
            l->kv = true;
            l->key_at = (uint32_t)(key.ptr - t.ptr);
            l->key_len = (uint32_t)key.size;
            /* The value starts after "=" and the blanks after it; the rest of the line is replaced. */
            const uint8_t *eq = memchr(raw.ptr, '=', raw.size);
            size_t at = (size_t)(eq - raw.ptr) + 1u;
            while (at < l->len && (raw.ptr[at] == ' ' || raw.ptr[at] == '\t')) at += 1u;
            l->val_at = (uint32_t)at;
        }
        l->sec = nh;
        pos = end + 1u;
    }
    u->n = n;
    u->nh = nh;
    size_t hb = 0u;
    if (PROVEN_CKD_MUL(&hb, (size_t)(nh > 0u ? nh : 1u), sizeof(uint32_t) + sizeof(rs_sec_kind_t))) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    proven_result_mem_mut_t hm = alloc.alloc_fn(alloc.ctx, hb, alignof(uint32_t));
    if (!proven_is_ok(hm.err)) return hm.err;
    u->hline = (uint32_t *)hm.value.ptr;
    u->kinds = (rs_sec_kind_t *)(u->hline + (nh > 0u ? nh : 1u));
    for (uint32_t i = 0u, h = 0u; i < n; ++i) {
        if (u->ln[i].header) u->hline[h++] = i;
    }
    return PROVEN_OK;
}

static bool rs_ln_blank(const rs_upd_t *u, uint32_t i) {
    return proven_u8str_view_trim(rs_ln_view(u, i)).size == 0u;
}

/* First line of section h's block: its header, or the comment lines right above it. */
static uint32_t rs_block_start(const rs_upd_t *u, uint32_t h) {
    uint32_t i = u->hline[h];
    while (i > 0u) {
        proven_u8str_view_t t = proven_u8str_view_trim(rs_ln_view(u, i - 1u));
        if (t.size == 0u || (t.ptr[0] != '#' && t.ptr[0] != ';')) break;
        --i;
    }
    return i;
}

static proven_err_t rs_out_range(const rs_upd_t *u, uint32_t from, uint32_t to, proven_allocator_t alloc, proven_u8str_t *out) {
    if (from >= to) return PROVEN_OK;
    size_t a = u->ln[from].off;
    size_t b = (size_t)u->ln[to - 1u].off + u->ln[to - 1u].len + u->ln[to - 1u].eol;
    return proven_u8str_append_grow(alloc, out, proven_u8str_view_slice(u->text, a, b - a));
}

/* Puts the profile sections of `io` in the order of `profiles`. Only their places are used: other
 * sections and the blank lines between sections stay. Nothing changes when the order is right. */
static proven_err_t rs_cfg_reorder(
    proven_u8str_t *io, const rs_profile_list_t *profiles, proven_u8str_view_t eol, proven_allocator_t alloc) {
    proven_result_mem_mut_t um = alloc.alloc_fn(alloc.ctx, sizeof(rs_upd_t) + sizeof(rs_profile_list_t),
                                                alignof(rs_upd_t));
    if (!proven_is_ok(um.err)) return um.err;
    rs_upd_t *u = (rs_upd_t *)um.value.ptr;
    memset(u, 0, sizeof(*u));
    rs_profile_list_t *now = (rs_profile_list_t *)(void *)(u + 1);
    rs_global_settings_t set;
    uint32_t *from = nullptr;             /* per header: the section whose block goes there */
    proven_u8str_t res = { 0 };
    proven_u8str_view_t text = proven_u8str_as_view(io);
    proven_u8str_view_t bom = rs_strip_bom(&text);
    u->text = text;
    proven_err_t err = rs_upd_scan(u, alloc);
    if (proven_is_ok(err)) err = rs_config_parse_impl(now, &set, nullptr, u->kinds, u->nh, proven_u8str_as_view(io));
    bool same = !proven_is_ok(err) || now->count != profiles->count;
    if (!same) {
        same = true;
        for (size_t i = 0u; i < now->count; ++i) {
            if (strcmp(now->items[i].name, profiles->items[i].name) != 0) same = false;
        }
    }
    if (same) goto done;

    size_t fb = 0u;
    if (PROVEN_CKD_MUL(&fb, (size_t)u->nh, sizeof(uint32_t))) { err = PROVEN_ERR_OUT_OF_BOUNDS; goto done; }
    proven_result_mem_mut_t fm = alloc.alloc_fn(alloc.ctx, fb, alignof(uint32_t));
    err = fm.err;
    if (!proven_is_ok(err)) goto done;
    from = (uint32_t *)fm.value.ptr;
    for (uint32_t h = 0u; h < u->nh; ++h) from[h] = h;
    uint32_t place = 0u;
    for (size_t i = 0u; i < profiles->count; ++i) {
        proven_u8str_view_t name = proven_u8str_view_from_cstr(profiles->items[i].name);
        for (uint32_t h = 0u; h < u->nh; ++h) {
            if (u->kinds[h] != RS_SEC_PROFILE || proven_u8str_view_eq(rs_hname(u, h), name) == 0) continue;
            while (place < u->nh && u->kinds[place] != RS_SEC_PROFILE) ++place;
            if (place >= u->nh) goto done;      /* cannot happen: one place per profile section */
            from[place++] = h;
        }
    }

    proven_result_u8str_t c = proven_u8str_create(alloc, text.size + 16u);
    err = c.err;
    if (!proven_is_ok(err)) goto done;
    res = c.value;
    if (bom.size > 0u) err = proven_u8str_append_grow(alloc, &res, bom);
    if (proven_is_ok(err)) err = rs_out_range(u, 0u, rs_block_start(u, 0u), alloc, &res);
    for (uint32_t h = 0u; proven_is_ok(err) && h < u->nh; ++h) {
        uint32_t end = h + 1u < u->nh ? rs_block_start(u, h + 1u) : u->n;
        uint32_t gap = end;                   /* the blank lines after the block stay in this place */
        while (gap > u->hline[h] + 1u && rs_ln_blank(u, gap - 1u)) --gap;
        uint32_t s = from[h];
        uint32_t s_end = s + 1u < u->nh ? rs_block_start(u, s + 1u) : u->n;
        while (s_end > u->hline[s] + 1u && rs_ln_blank(u, s_end - 1u)) --s_end;
        err = rs_out_range(u, rs_block_start(u, s), s_end, alloc, &res);
        if (proven_is_ok(err) && s != h && u->ln[s_end - 1u].eol == 0u) err = rs_out_eol_view(alloc, &res, eol);
        if (proven_is_ok(err)) err = rs_out_range(u, gap, end, alloc, &res);
    }
    if (proven_is_ok(err)) {
        proven_u8str_destroy(alloc, io);
        *io = res;
        res = (proven_u8str_t){ 0 };
    }

done:
    proven_u8str_destroy(alloc, &res);
    if (from != nullptr) alloc.free_fn(alloc.ctx, from);
    if (u->ln != nullptr) alloc.free_fn(alloc.ctx, u->ln);
    if (u->hline != nullptr) alloc.free_fn(alloc.ctx, u->hline);
    alloc.free_fn(alloc.ctx, um.value.ptr);
    return err;
}

proven_err_t rs_config_update(
    proven_u8str_view_t original,
    const rs_profile_list_t *profiles,
    const rs_global_settings_t *settings,
    const rs_config_keep_t *keep,
    proven_allocator_t alloc,
    proven_u8str_t *out) {
    if (profiles == nullptr || settings == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (original.size > 0u && original.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (original.size > (size_t)INT32_MAX) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (original.size > 0u && memchr(original.ptr, '\0', original.size) != nullptr) return PROVEN_ERR_INVALID_FORMAT;

    proven_result_mem_mut_t um = alloc.alloc_fn(alloc.ctx, sizeof(rs_upd_t) + sizeof(rs_profile_list_t),
                                                alignof(rs_upd_t));
    if (!proven_is_ok(um.err)) return um.err;
    rs_upd_t *u = (rs_upd_t *)um.value.ptr;
    memset(u, 0, sizeof(*u));
    rs_profile_list_t *old_p = (rs_profile_list_t *)(void *)(u + 1);
    proven_u8str_t old_fmt = { 0 }, new_fmt = { 0 }, res = { 0 };

    proven_u8str_view_t text = original;
    proven_u8str_view_t bom = rs_strip_bom(&text);
    u->text = text;
    proven_err_t err = rs_upd_scan(u, alloc);
    rs_global_settings_t old_s;
    if (proven_is_ok(err)) err = rs_config_parse_impl(old_p, &old_s, nullptr, u->kinds, u->nh, original);
    if (proven_is_ok(err)) err = rs_config_format(old_p, &old_s, alloc, &old_fmt);
    if (proven_is_ok(err)) err = rs_config_format(profiles, settings, alloc, &new_fmt);
    bool new_settings = false;
    if (proven_is_ok(err)) {
        err = rs_upd_plan(u, old_p, profiles, keep, proven_u8str_as_view(&old_fmt),
                          proven_u8str_as_view(&new_fmt), &new_settings);
    }
    proven_u8str_view_t eol = PROVEN_LIT("\n");
    for (uint32_t i = 0u; i < u->n; ++i) {
        if (u->ln[i].eol == 0u) continue;
        if (u->ln[i].eol == 2u) eol = PROVEN_LIT("\r\n");
        break;
    }
    if (proven_is_ok(err)) {
        proven_result_u8str_t c = proven_u8str_create(alloc, original.size + 256u);
        err = c.err;
        if (proven_is_ok(err)) res = c.value;
    }
    if (proven_is_ok(err)) err = rs_upd_emit(u, bom, eol, alloc, &res);
    if (proven_is_ok(err) && new_settings) {
        /* No [settings] in the file: a new one at the end, with what changed. */
        proven_u8str_view_t nf = proven_u8str_as_view(&new_fmt), of = proven_u8str_as_view(&old_fmt);
        err = rs_out_block_gap(alloc, &res, eol);
        if (proven_is_ok(err)) err = rs_out_lines(alloc, &res, PROVEN_LIT("[settings]\n"), eol);
        for (size_t k = 0u; proven_is_ok(err) && k < sizeof(k_rs_setting_keys) / sizeof(k_rs_setting_keys[0]); ++k) {
            proven_u8str_view_t ov = { 0 }, nv = { 0 };
            bool ho = rs_fmt_get(of, nullptr, k_rs_setting_keys[k], &ov);
            bool hn = rs_fmt_get(nf, nullptr, k_rs_setting_keys[k], &nv);
            if (!hn || (ho && proven_u8str_view_eq(ov, nv) != 0)) continue;
            if (!proven_is_ok(err = proven_u8str_append_grow(alloc, &res, proven_u8str_view_from_cstr(k_rs_setting_keys[k]))) ||
                !proven_is_ok(err = proven_u8str_append_grow(alloc, &res, PROVEN_LIT("="))) ||
                !proven_is_ok(err = proven_u8str_append_grow(alloc, &res, nv))) {
                break;
            }
            err = rs_out_eol_view(alloc, &res, eol);
        }
    }
    /* New profiles at the end, in list order. */
    for (size_t i = 0u; proven_is_ok(err) && i < profiles->count; ++i) {
        const rs_profile_t *p = &profiles->items[i];
        if (rs_profile_list_find(old_p, proven_u8str_view_from_cstr(p->name)) != nullptr) continue;
        proven_u8str_t one = { 0 };
        err = rs_profile_format_one(p, alloc, &one);
        if (proven_is_ok(err)) err = rs_out_block_gap(alloc, &res, eol);
        if (proven_is_ok(err)) err = rs_out_lines(alloc, &res, proven_u8str_as_view(&one), eol);
        proven_u8str_destroy(alloc, &one);
    }
    if (proven_is_ok(err)) err = rs_cfg_reorder(&res, profiles, eol, alloc);

    proven_u8str_destroy(alloc, &old_fmt);
    proven_u8str_destroy(alloc, &new_fmt);
    if (u->ln != nullptr) alloc.free_fn(alloc.ctx, u->ln);
    if (u->hline != nullptr) alloc.free_fn(alloc.ctx, u->hline);
    alloc.free_fn(alloc.ctx, um.value.ptr);
    if (!proven_is_ok(err)) {
        proven_u8str_destroy(alloc, &res);
        return err;
    }
    *out = res;
    return PROVEN_OK;
}
