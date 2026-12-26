/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include "rs_dns.h"
#include "rs_tunnel.h"
#include "rs_wg_conf.h"
#include "rs_wg_seal.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* The Tunnel row (Import .conf / Remove tunnel). 0 hides it for a profile
 * without a tunnel (D12); a profile that holds a sealed .conf always shows it. */
#define RS_WG_TUNNEL_UI 1

/* Width of a Saved Connections row (DIPs): fixed, so the delete buttons line up. */
enum { RS_CONN_ROW_W = 440 };

/* The problem with a profile's stored tunnel value, or nullptr when it can be opened with a
 * password (D14). `newer` gets an unknown algorithm name. */
static const wchar_t *rs_wg_stored_problem(const char *sealed, wchar_t *buf, size_t cap) {
    char name[RS_WG_NAME_CAP];
    switch (rs_wg_sealed_kind(sealed, name, sizeof(name))) {
    case RS_WG_SEALED_NONE:
    case RS_WG_SEALED_PASSWORD:
        return nullptr;
    case RS_WG_SEALED_OLD:
        return L"The WireGuard settings are from a test build: import the .conf again (a password is now needed)";
    case RS_WG_SEALED_NEWER: {
        wchar_t wn[RS_WG_NAME_CAP];
        rs_utf8_to_wide(name, wn, RS_WG_NAME_CAP);
        _snwprintf(buf, cap, L"The WireGuard settings were saved by a newer RubraSpice (unknown algorithm \"%ls\"): update RubraSpice", wn);
        buf[cap - 1u] = L'\0';
        return buf;
    }
    case RS_WG_SEALED_BAD:
    default:
        return L"The WireGuard settings are damaged: import the .conf again";
    }
}

/* One line about the profile's tunnel, for the editor. Keys and the endpoint never appear
 * here: the settings stay sealed until Connect. */
static void rs_wg_summarize(rs_win_app_t *app) {
    const size_t cap = sizeof(app->edit_wg_summary) / sizeof(app->edit_wg_summary[0]);
    if (app->edit_wg[0] == '\0') {
        wcscpy(app->edit_wg_summary, L"none (direct connection)");
        return;
    }
    wchar_t buf[200];
    const wchar_t *why = rs_wg_stored_problem(app->edit_wg, buf, 200u);
    _snwprintf(app->edit_wg_summary, cap, L"%ls", why != nullptr ? why : L"WireGuard, password-protected (asked at Connect)");
    app->edit_wg_summary[cap - 1u] = L'\0';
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
        if (rs_wg_sealed_kind(app->edit_wg, nullptr, 0) == RS_WG_SEALED_PASSWORD) {
            (void)slit_gui_button(w, ID_CONN_BTN_WG_PASSWORD, L"Change password...", 0u);
        }
        if (app->edit_wg[0] != '\0') (void)slit_gui_button(w, ID_CONN_BTN_WG_REMOVE, L"Remove tunnel", 0u);
        (void)slit_gui_break(w);
    }
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, ID_CONN_BTN_CONN, L"Connect", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, ID_CONN_BTN_SAVE, L"Save Profile", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_NEW, L"New", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DUP, L"Duplicate", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DEL, L"Delete", 0u);  /* never Esc: it deleted the profile */
    (void)slit_gui_button(w, ID_CONN_BTN_SETTINGS, L"Settings", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_LOG, L"Messages", 0u);
    (void)slit_gui_break(w);
    (void)slit_gui_break(w);

    /* The list last: it grows downwards and the details stay where they are. */
    (void)slit_gui_text(w, L"Saved Connections", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);

    if (app->cfg_unread) {
        (void)slit_gui_text(w, L"(rubraspice.ini could not be read: changes are not saved; see Messages)", SLIT_GUI_ERROR);
        (void)slit_gui_break(w);
    } else if (rs_conn_row_count(app) == 0u) {
        (void)slit_gui_text(w, L"(no saved connections yet: enter the details above and Save Profile)", SLIT_GUI_MUTED);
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
                .width = RS_CONN_ROW_W,       /* fixed, so the delete buttons form one column */
            };
            (void)slit_gui_put(w, &b);
            slit_gui_box up = {
                .id = ID_CONN_ROW_UP_BASE,
                .index = (int)i,
                .text = L"\u25b2",
                .len = -1,
                .behaviour = SLIT_GUI_B_PRESS,
                .flags = SLIT_GUI_ALIGN_CENTER | (i == 0u ? SLIT_GUI_DISABLED : 0),
                .width = 28,
            };
            (void)slit_gui_put(w, &up);
            slit_gui_box down = up;
            down.id = ID_CONN_ROW_DOWN_BASE;
            down.text = L"\u25bc";
            down.flags = SLIT_GUI_ALIGN_CENTER | (i + 1u == app->profiles.count ? SLIT_GUI_DISABLED : 0);
            (void)slit_gui_put(w, &down);
            slit_gui_box del = {
                .id = ID_CONN_ROW_DEL_BASE,
                .index = (int)i,
                .text = L"\u2715",
                .len = -1,
                .behaviour = SLIT_GUI_B_PRESS,
                .flags = SLIT_GUI_ALIGN_CENTER,
                .width = 28,
            };
            (void)slit_gui_put(w, &del);
            (void)slit_gui_break(w);
        }
    }
    /* Sections this version cannot read stay in the file; shown grey so they can be removed. */
    size_t kept = rs_config_keep_sections(&app->cfg_keep);
    for (size_t k = 0u; k < kept; ++k) {
        const rs_config_kept_t *ks = rs_config_keep_section_at(&app->cfg_keep, k);
        wchar_t wname[RS_PROFILE_NAME_CAP];
        rs_utf8_to_wide(ks->name, wname, RS_PROFILE_NAME_CAP);
        wchar_t row[256];
        _snwprintf(row, 256u, L"%ls%ls  (cannot be read: a newer RubraSpice or damaged; kept)",
                   wname[0] != L'\0' ? wname : L"(no name)", ks->name_cut && wname[0] != L'\0' ? L"\u2026" : L"");
        row[255] = L'\0';
        slit_gui_box b = {
            .id = 0,
            .text = row,
            .len = -1,
            .style = SLIT_GUI_MUTED,
            .width = RS_CONN_ROW_W,
        };
        (void)slit_gui_put(w, &b);
        slit_gui_box no_move = { .text = L"", .len = 0, .width = 28 };   /* where \u25b2 and \u25bc are above */
        (void)slit_gui_put(w, &no_move);
        (void)slit_gui_put(w, &no_move);
        slit_gui_box del = {
            .id = ID_CONN_KEPT_DEL_BASE,
            .index = (int)k,
            .text = L"\u2715",
            .len = -1,
            .behaviour = SLIT_GUI_B_PRESS,
            .flags = SLIT_GUI_ALIGN_CENTER,
            .width = 28,
        };
        (void)slit_gui_put(w, &del);
        (void)slit_gui_break(w);
    }

    (void)slit_gui_break(w);
}

size_t rs_conn_row_count(const rs_win_app_t *app) {
    return app->profiles.count + rs_config_keep_sections(&app->cfg_keep);
}

/* Removes kept section `k` from the file after asking (No is the default). */
static bool rs_conn_delete_kept(rs_win_app_t *app, slit_gui_win *w, int k) {
    const rs_config_kept_t *ks = (k >= 0) ? rs_config_keep_section_at(&app->cfg_keep, (size_t)k) : nullptr;
    if (ks == nullptr) return false;
    wchar_t ask[300] = { 0 }, wname[RS_PROFILE_NAME_CAP] = { 0 };
    rs_utf8_to_wide(ks->name, wname, RS_PROFILE_NAME_CAP);
    _snwprintf(ask, 300u,
               L"Remove \"%ls\" from rubraspice.ini?\n\nThis RubraSpice cannot read it (it was saved by a "
               L"newer version, or it is damaged). A newer RubraSpice may still use it.", wname);
    ask[299] = L'\0';
    if (!rs_win_ask_yes_no(slit_gui_hwnd(w), L"RubraSpice", ask, true)) {
        return false;
    }
    rs_config_keep_drop_section(&app->cfg_keep, app->alloc, (size_t)k);
    (void)slit_gui_set_status(w, rs_save_config_to_disk(app) ? L"Removed" : L"Failed to save rubraspice.ini");
    return true;
}

/* Deletes profile `idx` after asking (No is the default), then saves. The editor keeps an
 * unsaved draft of another profile; deleting the selected one selects the first. */
static bool rs_conn_delete_profile(rs_win_app_t *app, slit_gui_win *w, int idx) {
    if (idx < 0 || (size_t)idx >= app->profiles.count) return false;
    wchar_t ask[160] = { 0 }, wname[96] = { 0 };
    (void)MultiByteToWideChar(CP_UTF8, 0, app->profiles.items[idx].name, -1, wname, 96);
    wname[95] = L'\0';
    _snwprintf(ask, 160u, L"Delete the profile \"%ls\"?", wname);
    ask[159] = L'\0';
    if (!rs_win_ask_yes_no(slit_gui_hwnd(w), L"RubraSpice", ask, true)) {
        return false;
    }
    static rs_profile_list_t before;   /* large: not on the stack; only the UI thread comes here */
    before = app->profiles;
    (void)rs_profile_list_remove(&app->profiles, proven_u8str_view_from_cstr(before.items[idx].name));
    if (!rs_save_config_to_disk(app)) {
        app->profiles = before;
        (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
        return true;
    }
    if (idx == app->selected_idx) {
        app->selected_idx = app->profiles.count > 0u ? 0 : -1;
        rs_load_editor_from_selected(app);
    } else if (idx < app->selected_idx) {
        app->selected_idx -= 1;
    }
    (void)slit_gui_set_status(w, L"Deleted profile");
    return true;
}

/* Moves profile `idx` one place up (-1) or down (+1) and saves. The selection stays on its profile
 * and the editor, with any unsaved draft, is left alone. A failed save puts the order back. */
static bool rs_conn_move_profile(rs_win_app_t *app, slit_gui_win *w, int idx, int dir) {
    int to = idx + dir;
    if (idx < 0 || to < 0 || !rs_profile_list_move(&app->profiles, (size_t)idx, (size_t)to)) return false;
    if (!rs_save_config_to_disk(app)) {
        (void)rs_profile_list_move(&app->profiles, (size_t)to, (size_t)idx);
        (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
        return true;
    }
    if (app->selected_idx == idx) app->selected_idx = to;
    else if (app->selected_idx == to) app->selected_idx = idx;
    (void)slit_gui_set_status(w, dir < 0 ? L"Moved up" : L"Moved down");
    return true;
}

static bool rs_conn_kept_taken(void *ctx, proven_u8str_view_t name) {
    return rs_config_keep_has_section((const rs_config_keep_t *)ctx, name);
}

/* Copies the selected saved profile into a new draft named "<name> (copy)": every field, the
 * sealed tunnel included, as saved (edits not yet saved are not copied). Nothing is written until
 * Save Profile, so the name can be changed first. */
static bool rs_conn_duplicate(rs_win_app_t *app, slit_gui_win *w) {
    if (app->selected_idx < 0 || (size_t)app->selected_idx >= app->profiles.count) {
        (void)slit_gui_set_status(w, L"Select a saved connection to duplicate");
        return false;
    }
    if (app->profiles.count >= RS_MAX_PROFILES) {
        (void)slit_gui_set_status(w, L"No room for another profile (32 at most): delete one first");
        return false;
    }
    char name[RS_PROFILE_NAME_CAP];
    if (!rs_profile_copy_name(&app->profiles, app->profiles.items[app->selected_idx].name,
                              rs_conn_kept_taken, &app->cfg_keep, name)) {
        (void)slit_gui_set_status(w, L"No free name for a copy: rename or delete older copies");
        return false;
    }
    rs_load_editor_from_selected(app);       /* the saved values, not an unsaved draft */
    rs_utf8_to_wide(name, app->edit_name, RS_PROFILE_NAME_CAP);
    app->selected_idx = -1;
    (void)slit_gui_set_status(w, L"Copy made: change the name if you like, then Save Profile");
    return true;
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
        /* Read and check it first, so a bad file never asks for a password. */
        rs_wg_conf_diag_t d = { 0 };
        rs_wg_conf_t wc;
        proven_err_t err = (!rd || got == sizeof(text)) ? PROVEN_ERR_LIMIT
            : rs_wg_conf_parse((proven_u8str_view_t){ .ptr = text, .size = got }, &wc, &d);
        if (!proven_is_ok(err)) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof(text) });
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
        wchar_t ep[RS_WG_HOST_CAP];
        rs_utf8_to_wide(wc.endpoint_host, ep, RS_WG_HOST_CAP);
        wchar_t detail[200];
        uint32_t ad = wc.address.ip;
        _snwprintf(detail, 200u, L"WireGuard, password-protected (peer %ls:%u, address %u.%u.%u.%u%ls)",
                   ep, (unsigned)wc.endpoint_port, ad >> 24, (ad >> 16) & 255u, (ad >> 8) & 255u, ad & 255u,
                   wc.has_preshared_key ? L", preshared key" : L"");
        detail[199] = L'\0';
        rs_wg_conf_wipe(&wc);
        SecureZeroMemory(ep, sizeof(ep));

        char pw[RS_WG_PW_MAX + 1];
        if (!rs_prompt_new_tunnel_password(app->hinst, slit_gui_hwnd(w), pw, sizeof(pw))) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof(text) });
            SecureZeroMemory(detail, sizeof(detail));
            (void)slit_gui_set_status(w, L"Import cancelled: the WireGuard settings need a password");
            return false;
        }
        char sealed[RS_PROFILE_WG_CAP];
        HCURSOR old_cur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        err = rs_wg_conf_seal_pw(app->alloc, (proven_u8str_view_t){ .ptr = text, .size = got },
                                 (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = strlen(pw) },
                                 sealed, sizeof(sealed), &d);
        SetCursor(old_cur);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof(text) });
        SecureZeroMemory(pw, sizeof(pw));
        if (!proven_is_ok(err)) {
            SecureZeroMemory(detail, sizeof(detail));
            const wchar_t *why = err == PROVEN_ERR_UNSUPPORTED
                ? L"This build cannot encrypt the WireGuard settings: nothing was imported"
                : err == PROVEN_ERR_IO ? L"No random numbers from Windows: nothing was imported"
                : err == PROVEN_ERR_NOMEM ? L"Not enough memory to encrypt the WireGuard settings: nothing was imported"
                : L"The WireGuard settings could not be encrypted: nothing was imported";
            (void)slit_gui_set_status(w, why);
            char m8[256];
            (void)rs_wide_to_utf8(why, m8, sizeof(m8));
            rs_win_log_appendf_utf8("ERROR", "[Tunnel] %s", m8);
            return false;
        }
        memcpy(app->edit_wg, sealed, sizeof(app->edit_wg));
        SecureZeroMemory(sealed, sizeof(sealed));
        wcscpy(app->edit_wg_summary, detail);
        SecureZeroMemory(detail, sizeof(detail));
        (void)slit_gui_set_status(w, L"WireGuard .conf imported and encrypted with your password \u2014 Save Profile to keep it");
        rs_win_log_append_utf8("INFO", "[Tunnel] WireGuard .conf imported (encrypted with a password; keys and password not logged)");
        return true;
    }

    case ID_CONN_BTN_WG_PASSWORD: {
        char sealed[RS_PROFILE_WG_CAP];
        if (!rs_prompt_change_tunnel_password(app->hinst, slit_gui_hwnd(w), app->alloc, app->edit_wg, sealed, sizeof(sealed))) {
            (void)slit_gui_set_status(w, L"Tunnel password not changed");
            return false;
        }
        memcpy(app->edit_wg, sealed, sizeof(app->edit_wg));
        SecureZeroMemory(sealed, sizeof(sealed));
        rs_wg_summarize(app);
        (void)slit_gui_set_status(w, L"Tunnel password changed \u2014 Save Profile to keep it");
        rs_win_log_append_utf8("INFO", "[Tunnel] Tunnel password changed (WireGuard settings encrypted again; password not logged)");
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

    case ID_CONN_BTN_DUP:
        return rs_conn_duplicate(app, w);

    case ID_CONN_BTN_SAVE: {
        rs_profile_t p;
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Invalid profile (need Name, Host, Port 1..65535)");
            rs_win_log_append_utf8("WARN", "[Profile] Invalid profile fields (need Name, Host, Port 1..65535)");
            return false;
        }
        if (rs_config_keep_has_section(&app->cfg_keep, proven_u8str_view_from_cstr(p.name))) {
            (void)slit_gui_set_status(w, L"That name belongs to a kept section this version cannot read: choose another");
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
        return rs_conn_delete_profile(app, w, app->selected_idx);

    case ID_CONN_ROW_DEL_BASE:
        return rs_conn_delete_profile(app, w, e->index);

    case ID_CONN_ROW_UP_BASE:
        return rs_conn_move_profile(app, w, e->index, -1);

    case ID_CONN_ROW_DOWN_BASE:
        return rs_conn_move_profile(app, w, e->index, 1);

    case ID_CONN_KEPT_DEL_BASE:
        return rs_conn_delete_kept(app, w, e->index);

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
        const bool tunnel = (p.wg_conf_sealed[0] != '\0');
        if (tunnel) {
            /* A tunnelled profile never falls back to a direct connection. The settings stay
             * sealed until the session opens them with the password (AllowedIPs is checked there). */
            wchar_t buf[200];
            uint32_t hip = 0u;
            const wchar_t *why = rs_wg_stored_problem(p.wg_conf_sealed, buf, 200u);
            proven_u8str_view_t host = proven_u8str_view_from_cstr(p.host);
            if (why == nullptr && !proven_is_ok(rs_tunnel_parse_ipv4(host, &hip)) && !rs_dns_name_ok(host)) {
                why = L"Host must be an IPv4 address or a host name inside the tunnel";
            }
            if (why != nullptr) {
                (void)slit_gui_set_status(w, why);
                char m8[256];
                (void)rs_wide_to_utf8(why, m8, sizeof(m8));
                rs_win_log_appendf_utf8("ERROR", "[Tunnel] %s", m8);
                return false;
            }
        }
        char tunnel_pw[RS_WG_PW_MAX + 1] = { 0 };
        char user_utf8[129] = { 0 };
        char pw_utf8[256] = { 0 };
        bool prefer_sasl = false;
        bool got_creds = rs_prompt_password_modal(
            app->hinst,
            slit_gui_hwnd(w),
            app->edit_host,
            tunnel ? tunnel_pw : nullptr,
            tunnel ? sizeof(tunnel_pw) : 0u,
            user_utf8,
            sizeof(user_utf8),
            pw_utf8,
            sizeof(pw_utf8),
            &prefer_sasl);
        if (!got_creds) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)tunnel_pw, .size = sizeof(tunnel_pw) });
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)user_utf8, .size = sizeof(user_utf8) });
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw_utf8, .size = sizeof(pw_utf8) });
            return false;
        }
        bool opened = rs_win_viewer_open(
            app,
            &p,
            proven_u8str_view_from_cstr(user_utf8),
            proven_u8str_view_from_cstr(pw_utf8),
            proven_u8str_view_from_cstr(tunnel_pw),
            prefer_sasl ? RS_SPICE_AUTH_SASL : RS_SPICE_AUTH_AUTO);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)tunnel_pw, .size = sizeof(tunnel_pw) });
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
