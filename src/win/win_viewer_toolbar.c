/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>
#include <wchar.h>

const wchar_t k_key_tooltip[] =
    L"Passthrough Input (Ctrl+Alt+F12)\r\n"
    L"\r\n"
    L"Locks the mouse pointer inside the viewer area (for relative mouse mode) "
    L"and forwards Windows system keys (Win, Alt+Tab, Alt+Esc, Alt+F4, PrintScreen) "
    L"directly to the remote VM instead of your local desktop.\r\n"
    L"\r\n"
    L"Shortcuts:\r\n"
    L"  Ctrl+Alt+F12         Toggle Passthrough Input on/off\r\n"
    L"  Ctrl+Alt+Enter       Toggle Fullscreen\r\n"
    L"  Ctrl+Alt+End / Ins   Send Ctrl+Alt+Del to guest";

rs_share_state_t rs_viewer_share_state(rs_viewer_win_t *vw, bool *out_reconnect) {
    const rs_global_settings_t *st = &vw->app->settings;
    char active_dir[RS_PROFILE_CA_CAP];
    bool active_ro = true;
    bool connected = rs_win_session_get_webdav_active(vw->sess, active_dir, sizeof(active_dir), &active_ro);
    if (out_reconnect != nullptr) {
        *out_reconnect = rs_share_reconnect_pending(
            connected, active_dir, active_ro,
            st->webdav_enabled, st->webdav_share_dir, st->webdav_readonly);
    }
    return rs_share_state(st->webdav_enabled, st->webdav_share_dir, connected, active_ro);
}

/* Formats the Share tooltip; returns true when the text changed. */
static bool rs_tb_format_share_tip(rs_viewer_win_t *vw) {
    const size_t cap = sizeof(vw->tb_share_tip) / sizeof(vw->tb_share_tip[0]);
    bool reconnect = false;
    const wchar_t *head = L"";
    const wchar_t *body = L"";
    switch (rs_viewer_share_state(vw, &reconnect)) {
    case RS_SHARE_OFF:
        head = L"Shared Folder (Off)";
        body = L"Exchange files with the guest through a host folder (SPICE WebDAV). "
               L"Click to set it up in Settings; it starts on the next connection.";
        break;
    case RS_SHARE_WAITING:
        head = L"Shared Folder (Waiting)";
        body = L"The shared-folder channel is not up. The VM needs a webdav port device "
               L"and spice-webdavd running in the guest; Settings changes apply after reconnecting. "
               L"Click to open the host folder.";
        break;
    case RS_SHARE_ACTIVE_RO:
        head = L"Shared Folder (Active, Read-only)";
        body = L"The guest can read this host folder but cannot copy files into it. "
               L"Uncheck \"Read-only share\" in Settings and reconnect to receive files from the guest. "
               L"Click to open the host folder.";
        break;
    case RS_SHARE_ACTIVE_RW:
    default:
        head = L"Shared Folder (Active, Read/Write)";
        body = L"Files copied into the shared drive inside the guest appear in this host folder, "
               L"and the other way round. Click to open the host folder.";
        break;
    }
    wchar_t tip[sizeof(vw->tb_share_tip) / sizeof(vw->tb_share_tip[0])];
    _snwprintf(tip, cap, L"%ls\r\n\r\n%ls%ls", head, body,
               reconnect ? L"\r\n\r\nSettings changed since connecting: reconnect to apply." : L"");
    tip[cap - 1u] = L'\0';
    if (wcscmp(tip, vw->tb_share_tip) == 0) return false;
    wcscpy(vw->tb_share_tip, tip);
    return true;
}

/* Cheap refresh for hover: the share state can change without any click. */
void rs_tb_refresh_share_tip(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr || vw->tb_tooltip == nullptr) return;
    if (!rs_tb_format_share_tip(vw)) return;
    TOOLINFOW ti = {
        .cbSize = sizeof(ti),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_SHARE,
        .lpszText = vw->tb_share_tip,
    };
    SendMessageW(vw->tb_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

const wchar_t k_full_tooltip[] =
    L"F: Fullscreen / W: back to Window (Ctrl+Alt+Enter)";
const wchar_t k_help_tooltip[] =
    L"Guest Setup Help\r\n\r\n"
    L"Shows which guest pieces are working (vdagent, shared folder, audio) "
    L"and how to install virtio-win drivers and agents in the guest.";

void rs_tb_sync_tooltips(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr ||
        vw->tb_tooltip == nullptr || vw->tb_slit == nullptr) {
        return;
    }

    RECT key_r = { 0 };
    RECT clip_r = { 0 };
    RECT share_r = { 0 };
    (void)slit_gui_box_rect(vw->tb_slit, ID_TB_KEY, 0, &key_r);
    (void)slit_gui_box_rect(vw->tb_slit, ID_TB_CLIP, 0, &clip_r);
    (void)slit_gui_box_rect(vw->tb_slit, ID_TB_SHARE, 0, &share_r);
    vw->tb_key_rect = key_r;
    vw->tb_clip_rect = clip_r;
    vw->tb_share_rect = share_r;

    bool vd_ok = rs_win_session_is_vdagent_connected(vw->sess);
    if (!vd_ok) {
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Inactive)\r\n\r\n"
                   L"Waiting for SPICE vdagent inside the guest VM. "
                   L"Install/start spice-vdagentd in the guest to enable clipboard and file transfer.");
    } else if (vw->app->settings.clipboard_mode == RS_CLIP_OFF) {
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Paused)\r\n\r\n"
                   L"Guest vdagent is connected, but clipboard sharing is currently toggled OFF. "
                   L"Click Clip. to resume text sync.");
    } else {
        const char *mname = rs_clipboard_mode_name(vw->app->settings.clipboard_mode);
        wchar_t wm[64] = { 0 };
        rs_utf8_to_wide(mname, wm, 64u);
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Active: %ls)\r\n\r\n"
                   L"Guest vdagent is connected and UTF-8 clipboard synchronization is active. "
                   L"Click Clip. to pause or resume.",
                   wm);
    }
    vw->tb_clip_tip[255] = L'\0';

    TOOLINFOW ti_key = {
        .cbSize = sizeof(ti_key),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_KEY,
        .rect = vw->tb_key_rect,
    };
    SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti_key);

    TOOLINFOW ti_clip = {
        .cbSize = sizeof(ti_clip),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_CLIP,
        .rect = vw->tb_clip_rect,
        .lpszText = vw->tb_clip_tip,
    };
    SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti_clip);
    SendMessageW(vw->tb_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti_clip);

    static const int k_static_tip_ids[] = { ID_TB_FULL, ID_TB_HELP };
    for (size_t i = 0u; i < sizeof(k_static_tip_ids) / sizeof(k_static_tip_ids[0]); ++i) {
        TOOLINFOW ti = {
            .cbSize = sizeof(ti),
            .hwnd = vw->tb_hwnd,
            .uId = (UINT_PTR)k_static_tip_ids[i],
        };
        (void)slit_gui_box_rect(vw->tb_slit, k_static_tip_ids[i], 0, &ti.rect);
        SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }

    (void)rs_tb_format_share_tip(vw);
    TOOLINFOW ti_share = {
        .cbSize = sizeof(ti_share),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_SHARE,
        .rect = vw->tb_share_rect,
        .lpszText = vw->tb_share_tip,
    };
    SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti_share);
    SendMessageW(vw->tb_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti_share);
}

int rs_viewer_top_inset(const rs_viewer_win_t *vw) {
    if (vw != nullptr && vw->tb_pinned && vw->tb_slit != nullptr) {
        return slit_gui_px(vw->tb_slit, 34);
    }
    return 0;
}

void rs_viewer_layout_toolbar(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr || vw->tb_slit == nullptr) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right - cr.left;
    int tb_h = slit_gui_px(vw->tb_slit, 34);
    if (vw->tb_pinned) {
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, 0, 0, cw, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else if (vw->tb_floating_vis) {
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, 0, 0, cw, tb_h,
            SWP_NOACTIVATE | SWP_NOREDRAW);
        static const int k_ids[] = {
            ID_TB_PIN, ID_TB_FIT, ID_TB_FULL, ID_TB_KEY, ID_TB_CLIP,
            ID_TB_DISCONNECT, ID_TB_RES, ID_TB_UP, ID_TB_SHARE, ID_TB_LOG, ID_TB_HELP,
        };
        int max_r = 0;
        bool all_vis = true;
        for (size_t i = 0u; i < sizeof(k_ids) / sizeof(k_ids[0]); ++i) {
            RECT r = { 0 };
            if (!slit_gui_box_rect(vw->tb_slit, k_ids[i], 0, &r)) {
                all_vis = false;
                break;
            }
            if (r.right > max_r) max_r = r.right;
        }
        int want_w = (all_vis && max_r > 0) ? (max_r + slit_gui_px(vw->tb_slit, 8)) : cw;
        int tb_w = (cw < want_w) ? cw : want_w;
        int x = (cw - tb_w) / 2;
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, x, 0, tb_w, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
        InvalidateRect(vw->tb_hwnd, nullptr, FALSE);
    } else {
        ShowWindow(vw->tb_hwnd, SW_HIDE);
    }
    rs_tb_sync_tooltips(vw);
}

static void rs_tb_put_item(
    slit_gui_win *w,
    int id,
    const wchar_t *label,
    int behaviour,
    int value,
    unsigned flags) {
    slit_gui_box b = {
        .id = id,
        .text = label,
        .len = -1,
        .behaviour = behaviour,
        .flags = flags,
        .value = value,
        .width = 0,
    };
    (void)slit_gui_put(w, &b);
}

void rs_tb_describe(slit_gui_win *w, void *user) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;

    bool vd_ok = rs_win_session_is_vdagent_connected(vw->sess);
    bool clip_on = vd_ok && (vw->app->settings.clipboard_mode != RS_CLIP_OFF);

    rs_tb_put_item(
        w, ID_TB_PIN, L"Pin", SLIT_GUI_B_TOGGLE,
        (!vw->fullscreen && vw->tb_pinned) ? 1 : 0,
        vw->fullscreen ? SLIT_GUI_DISABLED : 0u);
    rs_tb_put_item(
        w, ID_TB_FIT, L"Fit", SLIT_GUI_B_TOGGLE,
        (vw->scale_mode == RS_SCALE_FIT) ? 1 : 0, 0u);
    rs_tb_put_item(
        w, ID_TB_FULL, vw->fullscreen ? L"W" : L"F", SLIT_GUI_B_PRESS,
        0, 0u);
    rs_tb_put_item(
        w, ID_TB_KEY, L"Key", SLIT_GUI_B_TOGGLE,
        vw->captured ? 1 : 0, 0u);
    rs_tb_put_item(
        w, ID_TB_CLIP, L"Clip.", SLIT_GUI_B_TOGGLE,
        clip_on ? 1 : 0, vd_ok ? 0u : SLIT_GUI_DISABLED);
    rs_tb_put_item(
        w, ID_TB_DISCONNECT, L"Disconnect", SLIT_GUI_B_PRESS,
        0, SLIT_GUI_CANCEL);
    rs_tb_put_item(
        w, ID_TB_RES, L"Res.", SLIT_GUI_B_PRESS,
        0, 0u);
    rs_tb_put_item(
        w, ID_TB_UP, L"Up", SLIT_GUI_B_PRESS,
        0, 0u);
    rs_tb_put_item(
        w, ID_TB_SHARE, L"Share", SLIT_GUI_B_PRESS,
        0, 0u);
    rs_tb_put_item(
        w, ID_TB_LOG, L"Log", SLIT_GUI_B_PRESS,
        0, 0u);
    rs_tb_put_item(
        w, ID_TB_HELP, L"?", SLIT_GUI_B_PRESS,
        0, 0u);
}

bool rs_tb_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    (void)w;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;
    switch (e->id) {
    case ID_TB_PIN:
        if (!vw->fullscreen) {
            vw->tb_pinned = (e->value != 0);
            if (!vw->tb_pinned) vw->tb_floating_vis = true;
            rs_viewer_layout_toolbar(vw);
            rs_viewer_sync_scrollbars(vw);
            InvalidateRect(vw->hwnd, nullptr, FALSE);
        }
        SetFocus(vw->hwnd);
        return true;

    case ID_TB_FIT:
        vw->scale_mode = (e->value != 0) ? RS_SCALE_FIT : RS_SCALE_ONE_TO_ONE;
        rs_viewer_sync_scrollbars(vw);
        rs_viewer_sync_info_ctx(vw);
        InvalidateRect(vw->hwnd, nullptr, FALSE);
        SetFocus(vw->hwnd);
        return false;

    case ID_TB_FULL:
        /* Deferred: the fullscreen switch re-lays-out and hides this toolbar. */
        if (vw->hwnd != nullptr) {
            PostMessageW(vw->hwnd, WM_APP_TOGGLE_FULLSCREEN, 0, 0);
        }
        return false;

    case ID_TB_LOG:
        rs_win_log_show(vw->app->hinst, nullptr);
        return false;

    case ID_TB_HELP:
        rs_win_guest_help_show(vw->app->hinst, nullptr, vw->sess, &vw->app->settings);
        return false;

    case ID_TB_KEY:
        rs_viewer_update_capture(vw, e->value != 0);
        if (!vw->captured) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_CLIP:
        if (rs_win_session_is_vdagent_connected(vw->sess)) {
            if (e->value != 0) {
                rs_clipboard_mode_t restore = vw->app->last_active_clip_mode;
                if (restore == RS_CLIP_OFF) restore = RS_CLIP_BIDIRECTIONAL;
                vw->app->settings.clipboard_mode = restore;
                rs_win_log_append_utf8("INFO", "[Clipboard] Sync enabled");
            } else {
                if (vw->app->settings.clipboard_mode != RS_CLIP_OFF) {
                    vw->app->last_active_clip_mode = vw->app->settings.clipboard_mode;
                }
                vw->app->settings.clipboard_mode = RS_CLIP_OFF;
                rs_win_log_append_utf8("INFO", "[Clipboard] Sync paused");
            }
            if (vw->sess != nullptr) {
                rs_win_session_update_settings(vw->sess, &vw->app->settings);
            }
            (void)rs_save_config_to_disk(vw->app);
            rs_tb_sync_tooltips(vw);
        }
        SetFocus(vw->hwnd);
        return true;

    case ID_TB_DISCONNECT:
        if (vw->hwnd != nullptr) {
            PostMessageW(vw->hwnd, WM_CLOSE, 0, 0);
        }
        return false;

    case ID_TB_RES:
        if (rs_viewer_open_res_dialog(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_UP:
        if (rs_viewer_do_upload(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_SHARE:
        if (rs_viewer_do_share(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    default:
        return false;
    }
}

LRESULT CALLBACK rs_tb_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (vw != nullptr && vw->tb_slit != nullptr) {
        LRESULT slit_res = 0;
        bool handled = slit_gui_handle_msg(vw->tb_slit, hwnd, msg, wp, lp, &slit_res);
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL ||
            msg == WM_LBUTTONUP || msg == WM_KEYDOWN || msg == WM_SIZE) {
            rs_tb_sync_tooltips(vw);
        }
        if (msg == WM_MOUSEMOVE) {
            rs_tb_refresh_share_tip(vw);
        }
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            return 0;
        }
        if (handled) {
            return slit_res;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

#endif /* _WIN32 */
