/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include "rs_tunnel.h"
#include "rs_wg_conf.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* The Tunnel row (Import .conf / Remove tunnel). 0 hides it for a profile
 * without a tunnel (D12); a profile that holds a sealed .conf always shows it. */
#define RS_WG_TUNNEL_UI 1

/* One line about the profile's tunnel, for the editor. Keys never appear. */
static void rs_wg_summarize(rs_win_app_t *app) {
    if (app->edit_wg[0] == '\0') {
        wcscpy(app->edit_wg_summary, L"none (direct connection)");
        return;
    }
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    if (!proven_is_ok(rs_wg_conf_unseal(app->edit_wg, &c, &d))) {
        wcscpy(app->edit_wg_summary, L"sealed for another Windows user \u2014 import the .conf again");
        return;
    }
    wchar_t ep[RS_WG_HOST_CAP];
    rs_utf8_to_wide(c.endpoint_host, ep, RS_WG_HOST_CAP);
    uint32_t a = c.address.ip;
    _snwprintf(app->edit_wg_summary, 200u, L"WireGuard, peer %ls:%u, address %u.%u.%u.%u%ls",
               ep, (unsigned)c.endpoint_port, a >> 24, (a >> 16) & 255u, (a >> 8) & 255u, a & 255u,
               c.has_preshared_key ? L", preshared key" : L"");
    app->edit_wg_summary[199] = L'\0';
    rs_wg_conf_wipe(&c);
}

void rs_load_editor_from_selected(rs_win_app_t *app) {
    if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
        const rs_profile_t *p = &app->profiles.items[app->selected_idx];
        rs_utf8_to_wide(p->name, app->edit_name, RS_PROFILE_NAME_CAP);
        rs_utf8_to_wide(p->host, app->edit_host, RS_PROFILE_HOST_CAP);
        _snwprintf(app->edit_port, 16u, L"%u", (unsigned)p->port);
        app->edit_port[15] = L'\0';
        app->edit_tls = p->use_tls;
        rs_utf8_to_wide(p->ca_path, app->edit_ca, RS_PROFILE_CA_CAP);
        memcpy(app->edit_wg, p->wg_conf_sealed, sizeof(app->edit_wg));
    } else {
        app->edit_name[0] = L'\0';
        app->edit_host[0] = L'\0';
        wcscpy(app->edit_port, L"5900");
        app->edit_tls = app->settings.default_tls;
        app->edit_ca[0] = L'\0';
        app->edit_wg[0] = '\0';
    }
    rs_wg_summarize(app);
}

static bool rs_build_profile_from_editor(const rs_win_app_t *app, rs_profile_t *out) {
    memset(out, 0, sizeof(*out));
    if (!rs_wide_to_utf8(app->edit_name, out->name, sizeof(out->name))) return false;
    if (!rs_wide_to_utf8(app->edit_host, out->host, sizeof(out->host))) return false;
    if (!rs_wide_to_utf8(app->edit_ca, out->ca_path, sizeof(out->ca_path))) return false;
    uint32_t p = 0u;
    if (!rs_win_parse_u32_strict(app->edit_port, 1u, 65535u, &p)) return false;
    out->port = (uint16_t)p;
    out->use_tls = app->edit_tls;
    memcpy(out->wg_conf_sealed, app->edit_wg, sizeof(out->wg_conf_sealed));
    return proven_is_ok(rs_profile_validate(out));
}

void rs_conn_describe(slit_gui_win *w, void *user) {
    rs_win_app_t *app = (rs_win_app_t *)user;
    (void)slit_gui_text(w, L"Saved Connections", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);

    if (app->profiles.count == 0u) {
        (void)slit_gui_text(w, L"(no saved connections yet \u2014 enter details below)", SLIT_GUI_MUTED);
        (void)slit_gui_break(w);
    } else {
        for (size_t i = 0u; i < app->profiles.count; ++i) {
            const rs_profile_t *p = &app->profiles.items[i];
            wchar_t wname[RS_PROFILE_NAME_CAP];
            wchar_t whost[RS_PROFILE_HOST_CAP];
            rs_utf8_to_wide(p->name, wname, RS_PROFILE_NAME_CAP);
            rs_utf8_to_wide(p->host, whost, RS_PROFILE_HOST_CAP);
            wchar_t row[256];
            _snwprintf(row, 256u, L"%ls  (%ls:%u, %ls%ls)",
                       wname, whost, (unsigned)p->port, p->use_tls ? L"TLS" : L"Plain",
                       p->wg_conf_sealed[0] != '\0' ? L", WireGuard" : L"");
            row[255] = L'\0';
            slit_gui_box b = {
                .id = ID_CONN_ROW_BASE,
                .index = (int)i,
                .text = row,
                .len = -1,
                .behaviour = SLIT_GUI_B_PICK,
                .form = SLIT_GUI_RADIO,
                .group = 1,
                .value = ((int)i == app->selected_idx),
            };
            (void)slit_gui_put(w, &b);
            (void)slit_gui_break(w);
        }
    }

    (void)slit_gui_break(w);
    (void)slit_gui_text(w, L"Profile Details", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);

    slit_gui_box lbl_name = { .text = L"Name:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_name);
    slit_gui_box ed_name = {
        .id = ID_CONN_EDIT_NAME, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_name, .cap = (int)RS_PROFILE_NAME_CAP, .width = 220,
    };
    (void)slit_gui_put(w, &ed_name);
    (void)slit_gui_break(w);

    slit_gui_box lbl_host = { .text = L"Host:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_host);
    slit_gui_box ed_host = {
        .id = ID_CONN_EDIT_HOST, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_host, .cap = (int)RS_PROFILE_HOST_CAP, .width = 220,
    };
    (void)slit_gui_put(w, &ed_host);

    slit_gui_box lbl_port = { .text = L"Port:", .len = -1, .style = SLIT_GUI_MUTED, .width = 42 };
    (void)slit_gui_put(w, &lbl_port);
    slit_gui_box ed_port = {
        .id = ID_CONN_EDIT_PORT, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_port, .cap = 16, .width = 72,
    };
    (void)slit_gui_put(w, &ed_port);
    (void)slit_gui_break(w);

    slit_gui_box lbl_ca = { .text = L"CA PEM:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_ca);
    slit_gui_box ed_ca = {
        .id = ID_CONN_EDIT_CA, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_ca, .cap = (int)RS_PROFILE_CA_CAP, .width = 260,
    };
    (void)slit_gui_put(w, &ed_ca);
    (void)slit_gui_button(w, ID_CONN_BTN_BROWSE, L"Browse...", 0u);
    (void)slit_gui_break(w);

    (void)slit_gui_check(w, ID_CONN_CHK_TLS, L"Verify TLS (uncheck for plaintext)", app->edit_tls);
    (void)slit_gui_break(w);

    if (RS_WG_TUNNEL_UI || app->edit_wg[0] != '\0') {
        slit_gui_box lbl_wg = { .text = L"Tunnel:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
        (void)slit_gui_put(w, &lbl_wg);
        (void)slit_gui_text(w, app->edit_wg_summary, 0u);
        (void)slit_gui_break(w);
        slit_gui_box wg_pad = { .text = L"", .len = 0, .width = 64 };
        (void)slit_gui_put(w, &wg_pad);
        if (RS_WG_TUNNEL_UI) (void)slit_gui_button(w, ID_CONN_BTN_WG_IMPORT, L"Import .conf...", 0u);
        if (app->edit_wg[0] != '\0') (void)slit_gui_button(w, ID_CONN_BTN_WG_REMOVE, L"Remove tunnel", 0u);
        (void)slit_gui_break(w);
    }
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, ID_CONN_BTN_CONN, L"Connect", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, ID_CONN_BTN_SAVE, L"Save Profile", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_NEW, L"New", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DEL, L"Delete", 0u);  /* never Esc: it deleted the profile */
    (void)slit_gui_button(w, ID_CONN_BTN_SETTINGS, L"Settings", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_LOG, L"Messages", 0u);
}

bool rs_conn_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    rs_win_app_t *app = (rs_win_app_t *)user;
    switch (e->id) {
    case ID_CONN_ROW_BASE:
        if (e->index >= 0 && (size_t)e->index < app->profiles.count) {
            app->selected_idx = e->index;
            rs_load_editor_from_selected(app);
            (void)slit_gui_set_status(w, L"Selected profile");
            return true;
        }
        return false;

    case ID_CONN_CHK_TLS:
        app->edit_tls = (e->value != 0);
        return false;

    case ID_CONN_EDIT_NAME:
    case ID_CONN_EDIT_HOST:
    case ID_CONN_EDIT_PORT:
    case ID_CONN_EDIT_CA:
        return true;

    case ID_CONN_BTN_BROWSE: {
        wchar_t path_buf[RS_PROFILE_CA_CAP] = { 0 };
        wcsncpy(path_buf, app->edit_ca, RS_PROFILE_CA_CAP - 1u);
        OPENFILENAMEW ofn = {
            .lStructSize = sizeof(ofn),
            .hwndOwner = slit_gui_hwnd(w),
            .lpstrFilter = L"Certificate Files (*.pem;*.crt;*.cer)\0*.pem;*.crt;*.cer\0All Files (*.*)\0*.*\0",
            .lpstrFile = path_buf,
            .nMaxFile = (DWORD)RS_PROFILE_CA_CAP,
            .lpstrTitle = L"Select CA Certificate PEM File",
            .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
        };
        BOOL picked = GetOpenFileNameW(&ofn);
        if (!picked && CommDlgExtendedError() == FNERR_INVALIDFILENAME) {
            path_buf[0] = L'\0';
            picked = GetOpenFileNameW(&ofn);
        }
        if (picked) {
            wcsncpy(app->edit_ca, path_buf, RS_PROFILE_CA_CAP - 1u);
            app->edit_ca[RS_PROFILE_CA_CAP - 1u] = L'\0';
            return true;
        }
        return false;
    }

    case ID_CONN_BTN_WG_IMPORT: {
        wchar_t path_buf[MAX_PATH] = { 0 };
        OPENFILENAMEW ofn = {
            .lStructSize = sizeof(ofn),
            .hwndOwner = slit_gui_hwnd(w),
            .lpstrFilter = L"WireGuard configuration (*.conf)\0*.conf\0All Files (*.*)\0*.*\0",
            .lpstrFile = path_buf,
            .nMaxFile = MAX_PATH,
            .lpstrTitle = L"Import a WireGuard .conf",
            .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
        };
        if (!GetOpenFileNameW(&ofn)) return false;
        HANDLE hf = CreateFileW(path_buf, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hf == INVALID_HANDLE_VALUE) {
            (void)slit_gui_set_status(w, L"Cannot open the .conf file");
            return false;
        }
        static uint8_t text[16384];
        DWORD got = 0u;
        BOOL rd = ReadFile(hf, text, sizeof(text), &got, nullptr);
        CloseHandle(hf);
        rs_wg_conf_diag_t d;
        char sealed[RS_PROFILE_WG_CAP];
        proven_err_t err = (!rd || got == sizeof(text)) ? PROVEN_ERR_LIMIT
            : rs_wg_conf_seal((proven_u8str_view_t){ .ptr = text, .size = got }, sealed, sizeof(sealed), &d);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof(text) });
        if (!proven_is_ok(err)) {
            wchar_t msg[200];
            wchar_t wkey[32];
            rs_utf8_to_wide(err == PROVEN_ERR_LIMIT ? "" : d.key, wkey, 32);
            const wchar_t *why = err == PROVEN_ERR_NOT_FOUND ? L"missing"
                               : err == PROVEN_ERR_UNSUPPORTED ? L"not supported (one [Peer], IPv4 Address)"
                               : err == PROVEN_ERR_LIMIT ? L"too large or too many entries"
                               : L"not valid";
            if (d.line > 0u) _snwprintf(msg, 200u, L"WireGuard .conf line %zu: %ls %ls", d.line, wkey, why);
            else _snwprintf(msg, 200u, L"WireGuard .conf: %ls %ls", wkey, why);
            msg[199] = L'\0';
            (void)slit_gui_set_status(w, msg);
            char m8[256];
            (void)rs_wide_to_utf8(msg, m8, sizeof(m8));
            rs_win_log_append_utf8("WARN", m8);
            return false;
        }
        memcpy(app->edit_wg, sealed, sizeof(app->edit_wg));
        rs_wg_summarize(app);
        (void)slit_gui_set_status(w, L"WireGuard .conf imported and sealed for this Windows user \u2014 Save Profile to keep it");
        rs_win_log_append_utf8("INFO", "[Tunnel] WireGuard .conf imported (keys sealed with DPAPI, not logged)");
        return true;
    }

    case ID_CONN_BTN_WG_REMOVE:
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)app->edit_wg, .size = sizeof(app->edit_wg) });
        rs_wg_summarize(app);
        (void)slit_gui_set_status(w, L"Tunnel removed \u2014 Save Profile to keep the change");
        return true;

    case ID_CONN_BTN_NEW:
        app->selected_idx = -1;
        rs_load_editor_from_selected(app);
        (void)slit_gui_set_status(w, L"New profile draft");
        return true;

    case ID_CONN_BTN_SAVE: {
        rs_profile_t p;
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Invalid profile (need Name, Host, Port 1..65535)");
            rs_win_log_append_utf8("WARN", "[Profile] Invalid profile fields (need Name, Host, Port 1..65535)");
            return false;
        }
        if (!proven_is_ok(rs_profile_list_add_or_update(&app->profiles, &p)) ||
            !rs_save_config_to_disk(app)) {
            (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
            return false;
        }
        const rs_profile_t *found = rs_profile_list_find(
            &app->profiles, proven_u8str_view_from_cstr(p.name));
        app->selected_idx = found ? (int)(found - app->profiles.items) : -1;
        (void)slit_gui_set_status(w, L"Saved to rubraspice.ini (passwords never saved)");
        return true;
    }

    case ID_CONN_BTN_DEL:
        if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
            wchar_t ask[160] = { 0 }, wname[96] = { 0 };
            (void)MultiByteToWideChar(CP_UTF8, 0, app->profiles.items[app->selected_idx].name, -1, wname, 96);
            wname[95] = L'\0';
            _snwprintf(ask, 160u, L"Delete the profile \"%ls\"?", wname);
            ask[159] = L'\0';
            if (MessageBoxW(slit_gui_hwnd(w), ask, L"RubraSpice", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
                return false;
            }
            proven_u8str_view_t nm = proven_u8str_view_from_cstr(
                app->profiles.items[app->selected_idx].name);
            (void)rs_profile_list_remove(&app->profiles, nm);
            (void)rs_save_config_to_disk(app);
            app->selected_idx = app->profiles.count > 0u ? 0 : -1;
            rs_load_editor_from_selected(app);
            (void)slit_gui_set_status(w, L"Deleted profile");
            return true;
        }
        return false;

    case ID_CONN_BTN_SETTINGS:
        if (rs_win_settings_dialog(app->hinst, slit_gui_hwnd(w), &app->settings)) {
            if (app->settings.clipboard_mode != RS_CLIP_OFF) {
                app->last_active_clip_mode = app->settings.clipboard_mode;
            }
            if (rs_save_config_to_disk(app)) {
                (void)slit_gui_set_status(w, L"Saved global settings to rubraspice.ini");
            } else {
                (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
            }
            if (app->selected_idx < 0) {
                app->edit_tls = app->settings.default_tls;
                return true;
            }
        }
        return false;

    case ID_CONN_BTN_LOG:
        rs_win_log_show(app->hinst, nullptr);
        return false;

    case ID_CONN_BTN_CONN: {
        rs_profile_t p;
        if (app->edit_name[0] == L'\0' && app->edit_host[0] != L'\0') {
            wcsncpy(app->edit_name, app->edit_host, RS_PROFILE_NAME_CAP - 1u);
        }
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Enter valid Host and Port (1..65535)");
            rs_win_log_append_utf8("WARN", "[Connect] Invalid Host or Port (must be non-empty Host and Port 1..65535)");
            return false;
        }
        if (p.wg_conf_sealed[0] != '\0') {
            /* A tunnelled profile never falls back to a direct connection. */
            rs_wg_conf_t wc;
            rs_wg_conf_diag_t wd;
            uint32_t hip = 0u;
            const wchar_t *why = nullptr;
            if (!proven_is_ok(rs_wg_conf_unseal(p.wg_conf_sealed, &wc, &wd))) {
                why = L"The WireGuard settings cannot be unsealed by this Windows user: import the .conf again";
            } else if (!proven_is_ok(rs_tunnel_parse_ipv4(proven_u8str_view_from_cstr(p.host), &hip))) {
                why = L"With WireGuard, Host must be an IPv4 address inside the tunnel";
            } else if (!rs_wg_conf_allows(&wc, hip)) {
                why = L"Host is outside the tunnel's AllowedIPs";
            }
            rs_wg_conf_wipe(&wc);
            if (why != nullptr) {
                (void)slit_gui_set_status(w, why);
                char m8[256];
                (void)rs_wide_to_utf8(why, m8, sizeof(m8));
                rs_win_log_appendf_utf8("ERROR", "[Tunnel] %s", m8);
                return false;
            }
        }
        char user_utf8[129] = { 0 };
        char pw_utf8[256] = { 0 };
        bool prefer_sasl = false;
        bool got_creds = rs_prompt_password_modal(
            app->hinst,
            slit_gui_hwnd(w),
            app->edit_host,
            user_utf8,
            sizeof(user_utf8),
            pw_utf8,
            sizeof(pw_utf8),
            &prefer_sasl);
        if (!got_creds) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)user_utf8, .size = sizeof(user_utf8) });
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw_utf8, .size = sizeof(pw_utf8) });
            return false;
        }
        bool opened = rs_win_viewer_open(
            app,
            &p,
            proven_u8str_view_from_cstr(user_utf8),
            proven_u8str_view_from_cstr(pw_utf8),
            prefer_sasl ? RS_SPICE_AUTH_SASL : RS_SPICE_AUTH_AUTO);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)user_utf8, .size = sizeof(user_utf8) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw_utf8, .size = sizeof(pw_utf8) });
        if (opened) {
            (void)slit_gui_hide(w);
        } else {
            (void)slit_gui_set_status(w, L"Failed to open session");
            rs_win_log_append_utf8("ERROR", "[Connect] Failed to create viewer window or start session thread");
            rs_win_log_show(app->hinst, nullptr);
        }
        return false;
    }

    default:
        return false;
    }
}

void rs_conn_on_close(slit_gui_win *w, void *user) {
    (void)w;
    rs_win_app_t *app = (rs_win_app_t *)user;
    if (app != nullptr && app->viewer != nullptr) {
        rs_viewer_close_to_list_ex(app->viewer, false);
    }
    PostQuitMessage(0);
}

#endif /* _WIN32 */
