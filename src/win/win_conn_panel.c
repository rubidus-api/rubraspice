/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

void rs_load_editor_from_selected(rs_win_app_t *app) {
    if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
        const rs_profile_t *p = &app->profiles.items[app->selected_idx];
        rs_utf8_to_wide(p->name, app->edit_name, RS_PROFILE_NAME_CAP);
        rs_utf8_to_wide(p->host, app->edit_host, RS_PROFILE_HOST_CAP);
        _snwprintf(app->edit_port, 16u, L"%u", (unsigned)p->port);
        app->edit_port[15] = L'\0';
        app->edit_tls = p->use_tls;
        rs_utf8_to_wide(p->ca_path, app->edit_ca, RS_PROFILE_CA_CAP);
    } else {
        app->edit_name[0] = L'\0';
        app->edit_host[0] = L'\0';
        wcscpy(app->edit_port, L"5900");
        app->edit_tls = app->settings.default_tls;
        app->edit_ca[0] = L'\0';
    }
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
            _snwprintf(row, 256u, L"%ls  (%ls:%u, %ls)",
                       wname, whost, (unsigned)p->port, p->use_tls ? L"TLS" : L"Plain");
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
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, ID_CONN_BTN_CONN, L"Connect", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, ID_CONN_BTN_SAVE, L"Save Profile", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_NEW, L"New", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DEL, L"Delete", SLIT_GUI_CANCEL);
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
