/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>
#include <string.h>

rs_viewport_layout_t rs_viewer_layout_calc(
    const rs_viewer_win_t *vw,
    int cw,
    int ch,
    uint32_t gw,
    uint32_t gh) {
    int top_inset = rs_viewer_top_inset(vw);
    uint32_t dpi = (uint32_t)rs_win_get_dpi(vw != nullptr ? vw->hwnd : nullptr);
    rs_hidpi_sync_t sync = (vw != nullptr && vw->app != nullptr)
        ? vw->app->settings.hidpi_sync : RS_HIDPI_SYNC_LOGICAL;
    return rs_compute_viewport_layout_dpi(
        vw->scale_mode, sync, cw, ch, gw, gh,
        top_inset, vw->scroll_x, vw->scroll_y, dpi);
}

void rs_viewer_sync_scrollbars(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->in_scroll_sync) return;
    vw->in_scroll_sync = true;

    uint32_t gw = 0u, gh = 0u;
    bool has_sz = (vw->sess != nullptr && rs_viewer_guest_size(vw, &gw, &gh));
    if (vw->scale_mode != RS_SCALE_ONE_TO_ONE || !has_sz) {
        vw->scroll_x = 0;
        vw->scroll_y = 0;
        ShowScrollBar(vw->hwnd, SB_BOTH, FALSE);
        vw->in_scroll_sync = false;
        return;
    }

    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cw, ch, gw, gh);
    int32_t vis_gw = vp.src_rect.right - vp.src_rect.left;
    int32_t vis_gh = vp.src_rect.bottom - vp.src_rect.top;

    if (vp.scroll_max_x > 0 && vis_gw > 0) {
        if (vw->scroll_x < 0) vw->scroll_x = 0;
        if (vw->scroll_x > vp.scroll_max_x) vw->scroll_x = vp.scroll_max_x;
        SCROLLINFO si = {
            .cbSize = sizeof(si),
            .fMask = SIF_RANGE | SIF_PAGE | SIF_POS,
            .nMin = 0,
            .nMax = (int)gw - 1,
            .nPage = (UINT)vis_gw,
            .nPos = vw->scroll_x,
        };
        ShowScrollBar(vw->hwnd, SB_HORZ, TRUE);
        SetScrollInfo(vw->hwnd, SB_HORZ, &si, TRUE);
    } else {
        vw->scroll_x = 0;
        ShowScrollBar(vw->hwnd, SB_HORZ, FALSE);
    }

    if (vp.scroll_max_y > 0 && vis_gh > 0) {
        if (vw->scroll_y < 0) vw->scroll_y = 0;
        if (vw->scroll_y > vp.scroll_max_y) vw->scroll_y = vp.scroll_max_y;
        SCROLLINFO si = {
            .cbSize = sizeof(si),
            .fMask = SIF_RANGE | SIF_PAGE | SIF_POS,
            .nMin = 0,
            .nMax = (int)gh - 1,
            .nPage = (UINT)vis_gh,
            .nPos = vw->scroll_y,
        };
        ShowScrollBar(vw->hwnd, SB_VERT, TRUE);
        SetScrollInfo(vw->hwnd, SB_VERT, &si, TRUE);
    } else {
        vw->scroll_y = 0;
        ShowScrollBar(vw->hwnd, SB_VERT, FALSE);
    }

    vw->in_scroll_sync = false;
}

uint32_t rs_viewer_shown_monitor(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->app == nullptr ||
        !vw->app->settings.monitors_one_window || vw->view_mon == 0u) {
        return 0u;
    }
    rs_win_monitor_info_t mi = { 0 };
    if (rs_win_session_get_monitor_info(vw->sess, vw->view_mon, &mi) &&
        mi.active && mi.width > 0u && mi.height > 0u) {
        return vw->view_mon;
    }
    return 0u;                                   /* that monitor went away: show the first */
}

bool rs_viewer_guest_size(const rs_viewer_win_t *vw, uint32_t *w, uint32_t *h) {
    if (vw == nullptr || vw->sess == nullptr || w == nullptr || h == nullptr) return false;
    uint32_t m = rs_viewer_shown_monitor(vw);
    if (m == 0u) return rs_win_session_get_surface_size(vw->sess, w, h);
    rs_win_monitor_info_t mi = { 0 };
    if (!rs_win_session_get_monitor_info(vw->sess, m, &mi) || mi.width == 0u || mi.height == 0u) return false;
    *w = mi.width;
    *h = mi.height;
    return true;
}

uint8_t rs_viewer_shown_display_id(const rs_viewer_win_t *vw) {
    uint32_t m = rs_viewer_shown_monitor(vw);
    if (m == 0u) return 0u;
    rs_win_monitor_info_t mi = { 0 };
    return rs_win_session_get_monitor_info(vw->sess, m, &mi) ? mi.display_id : 0u;
}

static void rs_viewer_update_title(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    wchar_t title[192];
    uint32_t max_m = 0u;
    uint32_t mons = (vw->sess != nullptr) ? rs_win_session_get_monitor_count(vw->sess, &max_m) : 0u;
    wchar_t mon[24] = L"";
    if (vw->app != nullptr && vw->app->settings.monitors_one_window && mons > 1u) {
        _snwprintf(mon, 24u, L" - Monitor %u", (unsigned)(rs_viewer_shown_monitor(vw) + 1u));
        mon[23] = L'\0';
    }
    if (vw->last_gw > 0u && vw->last_gh > 0u) {
        _snwprintf(title, 192u, L"RubraSpice - %ls%ls (%ux%u)",
                   vw->prof_name, mon, (unsigned)vw->last_gw, (unsigned)vw->last_gh);
    } else {
        _snwprintf(title, 192u, L"RubraSpice - %ls%ls", vw->prof_name, mon);
    }
    title[191] = L'\0';
    SetWindowTextW(vw->hwnd, title);
}

const char *rs_viewer_renderer_name(const rs_viewer_win_t *vw) {
    if (vw != nullptr && vw->d3d != nullptr) {
        return rs_win_d3d11_backend_name(vw->d3d);
    }
    return "GDI";
}

void rs_viewer_apply_topmost(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    SetWindowPos(vw->hwnd, vw->topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    rs_win_log_appendf_utf8("INFO", "[Viewer] Always on Top %s", vw->topmost ? "on" : "off");
}

bool rs_viewer_keep_aspect_active(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->fullscreen || !vw->app->settings.keep_aspect) return false;
    if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution) return false;
    return !IsZoomed(vw->hwnd);
}

/* The frame around the client area at the window's DPI. */
static void rs_viewer_frame_size(rs_viewer_win_t *vw, int *fw, int *fh) {
    const DWORD style = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_STYLE);
    const DWORD exstyle = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE);
    RECT frame = { 0, 0, 0, 0 };
    (void)AdjustWindowRectExForDpi(&frame, style, FALSE, exstyle, (UINT)rs_win_get_dpi(vw->hwnd));
    *fw = frame.right - frame.left;
    *fh = frame.bottom - frame.top;
}

/* WM_SIZING with Keep Aspect Ratio on: adjusts the dragged rectangle. */
static bool rs_viewer_on_sizing(rs_viewer_win_t *vw, int edge, RECT *rc) {
    if (!rs_viewer_keep_aspect_active(vw) || vw->sess == nullptr || rc == nullptr) return false;
    uint32_t gw = 0u, gh = 0u;
    if (!rs_viewer_guest_size(vw, &gw, &gh)) return false;
    int fw = 0, fh = 0;
    rs_viewer_frame_size(vw, &fw, &fh);
    int32_t r[4] = { rc->left, rc->top, rc->right, rc->bottom };
    if (!rs_keep_aspect_sizing(r, edge, gw, gh, fw, fh, rs_viewer_top_inset(vw))) return false;
    *rc = (RECT){ r[0], r[1], r[2], r[3] };
    return true;
}

void rs_viewer_snap_to_aspect(rs_viewer_win_t *vw) {
    if (!rs_viewer_keep_aspect_active(vw)) return;
    RECT rc;
    GetWindowRect(vw->hwnd, &rc);
    if (rs_viewer_on_sizing(vw, WMSZ_RIGHT, &rc)) {
        SetWindowPos(vw->hwnd, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void rs_viewer_size_to_guest(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->fullscreen || vw->sess == nullptr) return;
    uint32_t gw = 0u, gh = 0u;
    if (!rs_viewer_guest_size(vw, &gw, &gh) || gw == 0u || gh == 0u) {
        rs_win_log_append_utf8("INFO", "[Viewer] Size: no guest screen yet");
        return;
    }
    if (IsZoomed(vw->hwnd)) ShowWindow(vw->hwnd, SW_RESTORE);
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromWindow(vw->hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT wa = mi.rcWork;
    int fw = 0, fh = 0;
    rs_viewer_frame_size(vw, &fw, &fh);
    int32_t cw = 0, ch = 0;
    if (!rs_fit_window_to_guest(gw, gh, (wa.right - wa.left) - fw, (wa.bottom - wa.top) - fh,
                                rs_viewer_top_inset(vw), &cw, &ch)) {
        return;
    }
    const int ww = cw + fw, wh = ch + fh;
    RECT cur;
    GetWindowRect(vw->hwnd, &cur);
    int x = cur.left, y = cur.top;
    if (x + ww > wa.right) x = wa.right - ww;
    if (y + wh > wa.bottom) y = wa.bottom - wh;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    SetWindowPos(vw->hwnd, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    rs_win_log_appendf_utf8("INFO", "[Viewer] Size: window fitted to the %ux%u guest screen (%s)",
                            (unsigned)gw, (unsigned)gh, ((uint32_t)cw == gw) ? "1:1" : "scaled to the screen");
}

static LRESULT CALLBACK rs_canvas_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        /* The picture is presented by the viewer's WM_PAINT, which skips this child (WS_CLIPCHILDREN):
         * a repaint Windows asks of the canvas (monitor on again, unlocked, uncovered) goes there. */
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        HWND parent = GetParent(hwnd);
        if (parent != nullptr) InvalidateRect(parent, nullptr, FALSE);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* Shows the canvas at (0, y) w x h; no call when it is already there, so painting does not
 * invalidate the canvas and loop through its WM_PAINT. */
static void rs_viewer_place_canvas(rs_viewer_win_t *vw, int y, int w, int h) {
    RECT r;
    if (IsWindowVisible(vw->canvas_hwnd) && GetWindowRect(vw->canvas_hwnd, &r)) {
        MapWindowPoints(nullptr, vw->hwnd, (POINT *)&r, 2u);
        if (r.left == 0 && r.top == y && r.right - r.left == w && r.bottom - r.top == h) return;
    }
    SetWindowPos(vw->canvas_hwnd, HWND_BOTTOM, 0, y, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

/* Paints the viewer and its monitor windows again (monitor on, resume, display change). */
static void rs_viewer_repaint_all(rs_viewer_win_t *vw) {
    InvalidateRect(vw->hwnd, nullptr, FALSE);
    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        if (vw->sub_views[k].hwnd != nullptr) InvalidateRect(vw->sub_views[k].hwnd, nullptr, FALSE);
    }
}

/* GUID_CONSOLE_DISPLAY_STATE, spelled out so no extra import library is needed. */
static const GUID k_rs_console_display_state = {
    0x6fe69556u, 0x704au, 0x47a0u, { 0x8fu, 0x24u, 0xc2u, 0x8du, 0x93u, 0x6fu, 0xdau, 0x47u },
};

static void rs_viewer_teardown_d3d11(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->canvas_hwnd != nullptr && IsWindow(vw->canvas_hwnd)) {
        ShowWindow(vw->canvas_hwnd, SW_HIDE);
    }
    if (vw->d3d != nullptr) {
        rs_win_d3d11_destroy(vw->d3d);
        vw->d3d = nullptr;
    }
}

void rs_viewer_sync_info_ctx(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    rs_win_info_update_context(
        vw->sess, &vw->app->settings, vw->scale_mode,
        cr.right - cr.left, cr.bottom - cr.top, rs_win_get_dpi(vw->hwnd),
        rs_viewer_renderer_name(vw));
}

static void rs_viewer_set_fullscreen(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->fullscreen == enable) return;
    if (enable) {
        vw->saved_wp.length = sizeof(vw->saved_wp);
        (void)GetWindowPlacement(vw->hwnd, &vw->saved_wp);
        vw->saved_style = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_STYLE);
        vw->saved_exstyle = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE);
        vw->saved_tb_pinned = vw->tb_pinned;

        MONITORINFO mi = { .cbSize = sizeof(mi) };
        HMONITOR mon = MonitorFromWindow(vw->hwnd, MONITOR_DEFAULTTONEAREST);
        RECT rc = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (GetMonitorInfoW(mon, &mi)) {
            rc = mi.rcMonitor;
        }

        vw->fullscreen = true;
        vw->tb_pinned = false;
        vw->tb_floating_vis = false;
        vw->tb_by_handle = false;
        SetWindowLongPtrW(vw->hwnd, GWL_STYLE, (LONG_PTR)(WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN));
        SetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE, (LONG_PTR)WS_EX_APPWINDOW);
        SetWindowPos(
            vw->hwnd, HWND_TOP,
            rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        rs_viewer_layout_toolbar(vw);
        if (vw->app->settings.auto_capture_fullscreen) {
            rs_viewer_update_capture(vw, true);
        }
    } else {
        rs_viewer_release_capture(vw);
        vw->fullscreen = false;
        vw->tb_pinned = vw->saved_tb_pinned;
        vw->tb_floating_vis = false;
        vw->tb_by_handle = false;
        SetWindowLongPtrW(vw->hwnd, GWL_STYLE, (LONG_PTR)vw->saved_style);
        SetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE, (LONG_PTR)vw->saved_exstyle);
        if (vw->saved_wp.length == sizeof(vw->saved_wp)) {
            (void)SetWindowPlacement(vw->hwnd, &vw->saved_wp);
        }
        SetWindowPos(
            vw->hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (vw->topmost) {
            SetWindowPos(vw->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        rs_viewer_layout_toolbar(vw);
        rs_viewer_sync_kbd_hook(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    rs_tb_sync_tooltips(vw);
}

void rs_viewer_close_to_list_ex(rs_viewer_win_t *vw, bool show_list) {
    if (vw == nullptr) return;
    if (vw->modal_depth > 0) {
        if (!vw->close_pending) {
            vw->close_pending = true;
            vw->close_show_list = show_list;
        } else {
            vw->close_show_list = vw->close_show_list && show_list;
        }
        return;
    }
    if (vw->disconnecting) return;
    vw->disconnecting = true;
    KillTimer(vw->hwnd, IDT_TB_AUTOHIDE);
    KillTimer(vw->hwnd, IDT_AUTO_RESIZE);
    KillTimer(vw->hwnd, IDT_REPRESENT);
    KillTimer(vw->hwnd, IDT_BLANK);
    KillTimer(vw->hwnd, IDT_REDRAW);
    if (vw->power_note != nullptr) {
        (void)UnregisterPowerSettingNotification(vw->power_note);
        vw->power_note = nullptr;
    }
    if (vw->clip_listening && vw->hwnd != nullptr) {
        (void)RemoveClipboardFormatListener(vw->hwnd);
        vw->clip_listening = false;
    }
    rs_win_info_close();
    rs_win_guest_help_close();
    rs_sub_viewers_close_all(vw);
    rs_viewer_release_capture(vw);
    rs_viewer_sync_kbd_hook(vw);
    if (vw->sess != nullptr) {
        rs_win_session_stop(vw->sess);
        vw->sess = nullptr;
    }
    rs_viewer_teardown_d3d11(vw);
    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        if (vw->sub_views[k].d3d != nullptr) {
            rs_win_d3d11_destroy(vw->sub_views[k].d3d);
            vw->sub_views[k].d3d = nullptr;
        }
    }
    if (vw->canvas_hwnd != nullptr) {
        DestroyWindow(vw->canvas_hwnd);
        vw->canvas_hwnd = nullptr;
    }
    if (vw->guest_cursor != nullptr) {
        DestroyIcon(vw->guest_cursor);
        vw->guest_cursor = nullptr;
    }
    if (vw->bg_brush != nullptr) {
        DeleteObject(vw->bg_brush);
        vw->bg_brush = nullptr;
    }
    if (vw->status_font != nullptr) {
        DeleteObject(vw->status_font);
        vw->status_font = nullptr;
    }
    if (vw->tb_tooltip != nullptr) {
        DestroyWindow(vw->tb_tooltip);
        vw->tb_tooltip = nullptr;
    }
    if (vw->tb_slit != nullptr) {
        (void)slit_gui_detach(vw->tb_slit);
        vw->tb_slit = nullptr;
    }
    rs_win_app_t *app = vw->app;
    if (vw->tb_hwnd != nullptr) {
        SetWindowLongPtrW(vw->tb_hwnd, GWLP_USERDATA, 0);
    }
    if (vw->tb_handle != nullptr) {
        SetWindowLongPtrW(vw->tb_handle, GWLP_USERDATA, 0);
    }
    if (vw->hwnd != nullptr) {
        SetWindowLongPtrW(vw->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(vw->hwnd);
        vw->hwnd = nullptr;
    }
    if (app != nullptr && app->viewer == vw) {
        app->viewer = nullptr;
    }
    if (app != nullptr) {
        app->alloc.free_fn(app->alloc.ctx, vw);
        if (show_list && app->conn_win != nullptr) {
            (void)slit_gui_show(app->conn_win);
            (void)slit_gui_invalidate(app->conn_win);
        }
    }
}

void rs_viewer_close_to_list(rs_viewer_win_t *vw) {
    rs_viewer_close_to_list_ex(vw, true);
}

static void rs_viewer_modal_enter(rs_viewer_win_t *vw) {
    if (vw != nullptr) ++vw->modal_depth;
}

static bool rs_viewer_modal_leave(rs_viewer_win_t *vw) {
    if (vw == nullptr) return false;
    if (vw->modal_depth > 0) --vw->modal_depth;
    if (vw->modal_depth == 0 && vw->close_pending) {
        bool show = vw->close_show_list;
        vw->close_pending = false;
        rs_viewer_close_to_list_ex(vw, show);
        return false;
    }
    return !vw->disconnecting;
}

bool rs_viewer_do_upload(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return false;
    if (!vw->app->settings.file_xfer_enabled) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload unavailable: file transfer is disabled in Settings");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }
    if (!rs_win_session_is_vdagent_connected(vw->sess)) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload unavailable: guest vdagent is not connected");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }
    wchar_t path_buf[1024] = { 0 };
    OPENFILENAMEW ofn = {
        .lStructSize = sizeof(ofn),
        .hwndOwner = vw->hwnd,
        .lpstrFilter = L"All Files (*.*)\0*.*\0",
        .lpstrFile = path_buf,
        .nMaxFile = 1024,
        .lpstrTitle = L"Upload File to Remote Guest (SPICE vdagent)",
        .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
    };
    rs_viewer_modal_enter(vw);
    BOOL picked = GetOpenFileNameW(&ofn);
    if (!rs_viewer_modal_leave(vw)) return false;
    if (picked && vw->sess != nullptr) {
        if (rs_win_session_upload_file(vw->sess, path_buf)) {
            rs_win_log_show(vw->app->hinst, nullptr);
        }
    }
    return true;
}

static void rs_viewer_explore_dir(rs_viewer_win_t *vw, const wchar_t *dir) {
    HINSTANCE r = ShellExecuteW(vw->hwnd, L"explore", dir, nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        rs_win_log_append_utf8("ERROR", "[Xfer] Cannot open the folder in Explorer");
        rs_win_log_show(vw->app->hinst, nullptr);
    }
}

bool rs_viewer_open_received_dir(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return false;
    wchar_t dl_dir[512] = { 0 };
    if (!rs_resolve_downloads_dir(vw->app, dl_dir, 512u)) {
        rs_win_log_append_utf8("ERROR", "[Xfer] Cannot resolve the received files folder");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }
    /* Files arrive here only when the guest sends them; create it so Explorer can open it. */
    (void)SHCreateDirectoryExW(nullptr, dl_dir, nullptr);
    rs_viewer_explore_dir(vw, dl_dir);
    return true;
}

bool rs_viewer_do_share(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return false;
    const rs_global_settings_t *st = &vw->app->settings;
    bool reconnect = false;
    rs_share_state_t state = rs_viewer_share_state(vw, &reconnect);

    if (state == RS_SHARE_OFF) {
        rs_viewer_modal_enter(vw);
        bool yes = rs_win_ask_yes_no(
            vw->hwnd, L"Shared Folder",
            L"The shared folder is off.\r\n\r\n"
            L"It lets you exchange files with the guest through a host folder: "
            L"the guest sees it as a network drive (Windows) or \"Spice client folder\" (Linux). "
            L"The VM needs a SPICE webdav port device and spice-webdavd running in the guest.\r\n\r\n"
            L"Open Settings to check \"Enable WebDAV folder sharing\" and pick a Shared folder? "
            L"The change takes effect on the next connection.",
            false);
        if (!rs_viewer_modal_leave(vw)) return false;
        if (yes) {
            PostMessageW(vw->hwnd, WM_SYSCOMMAND, (WPARAM)ID_SYS_SETTINGS, 0);
        }
        return true;
    }

    /* While connected, open the folder the guest actually sees, not a newer Settings value. */
    char dir_u8[RS_PROFILE_CA_CAP];
    bool active_ro = true;
    if (!rs_win_session_get_webdav_active(vw->sess, dir_u8, sizeof(dir_u8), &active_ro)) {
        snprintf(dir_u8, sizeof(dir_u8), "%s", st->webdav_share_dir);
    }

    wchar_t raw_w[512] = { 0 };
    wchar_t dir_w[512] = { 0 };
    rs_utf8_to_wide(dir_u8, raw_w, 512u);
    DWORD fn = GetFullPathNameW(raw_w, 512u, dir_w, nullptr);
    DWORD attrs = (fn > 0u && fn < 512u) ? GetFileAttributesW(dir_w) : INVALID_FILE_ATTRIBUTES;
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        rs_win_log_append_utf8("ERROR", "[WebDAV] Shared folder does not exist; check \"Shared folder\" in Settings");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }

    if (state == RS_SHARE_WAITING) {
        rs_win_log_append_utf8(
            "WARN", "[WebDAV] Shared folder is not connected to the guest "
                    "(needs a webdav port device and spice-webdavd in the guest; Settings changes apply after reconnecting)");
    } else if (state == RS_SHARE_ACTIVE_RO) {
        rs_win_log_append_utf8(
            "INFO", "[WebDAV] Shared folder is read-only: the guest cannot copy files into it "
                    "(uncheck \"Read-only share\" in Settings, then reconnect)");
    }
    if (reconnect) {
        rs_win_log_append_utf8(
            "INFO", "[WebDAV] Shared folder Settings changed since connecting; reconnect to apply them");
    }
    rs_viewer_explore_dir(vw, dir_w);
    return true;
}

static void rs_viewer_apply_settings_change(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->app->settings.clipboard_mode != RS_CLIP_OFF) {
        vw->app->last_active_clip_mode = vw->app->settings.clipboard_mode;
    }
    if (vw->sess != nullptr) {
        rs_win_session_update_settings(vw->sess, &vw->app->settings);
    }
    vw->scale_mode = vw->app->settings.scale_mode;
    vw->d3d_failed = false;
    vw->d3d_resets = 0u;
    if (vw->app->settings.renderer == RS_RENDERER_GDI) {
        rs_viewer_teardown_d3d11(vw);
    }
    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        vw->sub_views[k].d3d_failed = false;
        if (vw->app->settings.renderer == RS_RENDERER_GDI && vw->sub_views[k].d3d != nullptr) {
            rs_win_d3d11_destroy(vw->sub_views[k].d3d);
            vw->sub_views[k].d3d = nullptr;
        }
        if (vw->sub_views[k].hwnd != nullptr) {
            InvalidateRect(vw->sub_views[k].hwnd, nullptr, FALSE);
        }
    }
    if (vw->tb_by_handle && !vw->app->settings.toolbar_handle) {
        vw->tb_by_handle = false;           /* the handle is gone: so is the bar it opened */
        vw->tb_floating_vis = false;
    }
    if (!vw->fullscreen) {
        vw->tb_pinned = vw->app->settings.toolbar_pinned;
        if (vw->tb_pinned) {
            vw->tb_floating_vis = false;
            vw->tb_by_handle = false;
        }
        rs_viewer_layout_toolbar(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    if (vw->sess != nullptr && vw->hwnd != nullptr) {
        vw->cursor_gen = 0u;
        PostMessageW(vw->hwnd, WM_APP_CURSOR_READY, 0, 0);
        if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution) {
            SetTimer(vw->hwnd, IDT_AUTO_RESIZE, 50u, nullptr);
        }
    }
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    rs_tb_sync_tooltips(vw);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
}

/* Redraw Guest Screen (M menu): a Windows guest whose display slept may redraw only what changes,
 * leaving black or stale parts. A mode change makes it redraw everything, so the guest agent is asked
 * for a size 8 pixels narrower and, RS_REDRAW_BACK_MS later, for the size it had. Only when the user
 * asks: the guest screen flickers once. */
static void rs_viewer_redraw_guest(rs_viewer_win_t *vw) {
    if (vw->sess == nullptr || vw->redraw_w != 0u) return;
    if (!rs_win_session_is_vdagent_connected(vw->sess)) {
        rs_win_log_append_utf8("WARN", "[Display] Redraw Guest Screen needs the SPICE agent in the guest "
                               "(M > Help: Guest Setup)");
        return;
    }
    uint32_t w = 0u, h = 0u;
    if (!rs_win_session_redraw_size(vw->sess, &w, &h)) {
        rs_win_log_append_utf8("WARN", "[Display] Redraw Guest Screen works with one guest monitor only; "
                               "change the resolution in Res. instead");
        return;
    }
    uint32_t bump = (w - 8u >= RS_FORCED_W_MIN) ? w - 8u : w + 8u;
    vw->redraw_w = w;
    vw->redraw_h = h;
    rs_win_session_send_monitors_config(vw->sess, bump, h);
    rs_win_log_appendf_utf8("INFO", "[Display] Redraw Guest Screen: %ux%u for a moment, then back",
                            (unsigned)bump, (unsigned)h);
    SetTimer(vw->hwnd, IDT_REDRAW, RS_REDRAW_BACK_MS, nullptr);
}

/* Auto-Resize Guest: ask the guest for the window's size now (not only on the next resize). */
/* Auto-Resize asks for one monitor of the window's size; with several guest monitors that request
 * would switch the others off, so it is not sent then. */
static bool rs_viewer_single_monitor(const rs_viewer_win_t *vw) {
    uint32_t max_m = 0u;
    return vw->sess == nullptr || rs_win_session_get_monitor_count(vw->sess, &max_m) <= 1u;
}

static void rs_viewer_auto_resize_now(rs_viewer_win_t *vw) {
    if (vw->sess == nullptr || vw->scale_mode != RS_SCALE_AUTO_RESIZE || vw->app->settings.force_resolution) return;
    if (!rs_viewer_single_monitor(vw)) return;
    RECT cr_now;
    GetClientRect(vw->hwnd, &cr_now);
    int avail_w = cr_now.right - cr_now.left;
    int avail_h = (cr_now.bottom - cr_now.top) - rs_viewer_top_inset(vw);
    uint32_t tw = 0u, th = 0u;
    rs_compute_guest_target_resolution(
        vw->app->settings.hidpi_sync, avail_w, avail_h,
        (uint32_t)rs_win_get_dpi(vw->hwnd), &tw, &th);
    if (avail_w > 0 && avail_h > 0 && tw >= RS_FORCED_W_MIN && th >= RS_FORCED_H_MIN) {
        rs_win_session_send_monitors_config(vw->sess, tw, th);
    }
}

void rs_viewer_set_scale_mode(rs_viewer_win_t *vw, rs_scale_mode_t mode) {
    if (vw == nullptr || mode >= RS_SCALE_MODE_COUNT) return;
    vw->scale_mode = mode;
    vw->app->settings.scale_mode = mode;
    if (mode == RS_SCALE_AUTO_RESIZE) vw->app->settings.force_resolution = false;  /* follow the window */
    (void)rs_save_config_to_disk(vw->app);
    if (vw->sess != nullptr) {
        rs_win_session_update_settings(vw->sess, &vw->app->settings);
        rs_viewer_auto_resize_now(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
    rs_win_log_appendf_utf8("INFO", "[Viewer] Screen mode: %s", rs_scale_mode_name(mode));
}

bool rs_viewer_open_res_dialog(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return false;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    uint32_t gw = 0u, gh = 0u;
    if (vw->sess != nullptr) (void)rs_viewer_guest_size(vw, &gw, &gh);
    int dpi = rs_win_get_dpi(vw->hwnd);
    uint32_t max_mons = 1u;
    uint32_t act_mons = (vw->sess != nullptr)
        ? rs_win_session_get_monitor_count(vw->sess, &max_mons) : 1u;
    if (act_mons == 0u) act_mons = 1u;

    rs_res_dlg_state_t st = {
        .guest_w = gw,
        .guest_h = gh,
        .client_w = cr.right - cr.left,
        .client_h = (cr.bottom - cr.top) - rs_viewer_top_inset(vw),
        .host_dpi = dpi,
        .scale_mode = vw->scale_mode,
        .hidpi_sync = vw->app->settings.hidpi_sync,
        .force_resolution = vw->app->settings.force_resolution,
        .forced_width = vw->app->settings.forced_width,
        .forced_height = vw->app->settings.forced_height,
        .fullscreen = vw->fullscreen,
        .active_monitors = act_mons,
        .max_monitors = max_mons,
        .desired_monitors = act_mons,
        .one_window = vw->app->settings.monitors_one_window,
        .view_mon = rs_viewer_shown_monitor(vw),
        .action = RS_RES_ACT_APPLY,
    };
    rs_viewer_modal_enter(vw);
    bool accepted = rs_win_res_dialog(vw->app->hinst, vw->hwnd, &st);
    if (!rs_viewer_modal_leave(vw)) return false;
    if (!accepted) return true;

    bool fs_changed = (st.fullscreen != vw->fullscreen);
    bool hidpi_changed = (st.hidpi_sync != vw->app->settings.hidpi_sync);
    vw->scale_mode = st.scale_mode;
    vw->app->settings.scale_mode = st.scale_mode;
    vw->app->settings.hidpi_sync = st.hidpi_sync;
    vw->app->settings.force_resolution = st.force_resolution;
    vw->app->settings.forced_width = st.forced_width;
    vw->app->settings.forced_height = st.forced_height;
    bool mon_changed = (st.one_window != vw->app->settings.monitors_one_window) ||
                       (st.one_window && st.view_mon != rs_viewer_shown_monitor(vw));
    vw->app->settings.monitors_one_window = st.one_window;
    vw->view_mon = st.one_window ? st.view_mon : 0u;
    (void)rs_save_config_to_disk(vw->app);
    if (mon_changed) {
        rs_sub_viewers_sync(vw);
        rs_viewer_update_title(vw);
        rs_win_log_appendf_utf8("INFO", st.one_window ? "[Display] One window: showing guest monitor %u"
                                                      : "[Display] Each guest monitor in its own window",
                                (unsigned)(rs_viewer_shown_monitor(vw) + 1u));
    }

    if (fs_changed) {
        rs_viewer_set_fullscreen(vw, st.fullscreen);
    }
    if (vw->sess != nullptr) {
        rs_win_session_update_settings(vw->sess, &vw->app->settings);
        if (st.desired_monitors > 0u && st.desired_monitors != act_mons) {
            rs_viewer_request_monitor_count(vw, st.desired_monitors);
        }
        if (hidpi_changed) {
            vw->cursor_gen = 0u;
            PostMessageW(vw->hwnd, WM_APP_CURSOR_READY, 0, 0);
        }
        rs_viewer_auto_resize_now(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    InvalidateRect(vw->hwnd, nullptr, FALSE);

    switch (st.action) {
    case RS_RES_ACT_CAD:
        rs_viewer_send_ctrl_alt_del(vw);
        break;
    case RS_RES_ACT_INFO: {
        RECT cr2;
        GetClientRect(vw->hwnd, &cr2);
        rs_win_info_show(
            vw->app->hinst, vw->hwnd, vw->sess, &vw->app->settings,
            vw->scale_mode, cr2.right - cr2.left, cr2.bottom - cr2.top,
            rs_win_get_dpi(vw->hwnd), rs_viewer_renderer_name(vw));
        break;
    }
    case RS_RES_ACT_MESSAGES:
        rs_win_log_show(vw->app->hinst, nullptr);
        break;
    case RS_RES_ACT_SETTINGS: {
        rs_viewer_modal_enter(vw);
        bool set_ok = rs_win_settings_dialog(vw->app->hinst, vw->hwnd, &vw->app->settings);
        if (!rs_viewer_modal_leave(vw)) return false;
        if (set_ok) {
            (void)rs_save_config_to_disk(vw->app);
            rs_viewer_apply_settings_change(vw);
        }
        break;
    }
    case RS_RES_ACT_RECEIVED:
        (void)rs_viewer_open_received_dir(vw);
        break;
    case RS_RES_ACT_USB:
        rs_viewer_modal_enter(vw);
        rs_win_usb_dialog(vw->app->hinst, vw->hwnd, vw->sess);
        if (!rs_viewer_modal_leave(vw)) return false;
        break;
    case RS_RES_ACT_APPLY:
    default:
        break;
    }
    return true;
}

static LRESULT CALLBACK rs_viewer_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        vw = (rs_viewer_win_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        return 0;
    }
    if (vw == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_DESTROY) {
        if (!vw->disconnecting) {
            KillTimer(hwnd, IDT_TB_AUTOHIDE);
            KillTimer(hwnd, IDT_AUTO_RESIZE);
            KillTimer(hwnd, IDT_REPRESENT);
            KillTimer(hwnd, IDT_BLANK);
            KillTimer(hwnd, IDT_REDRAW);
            if (vw->power_note != nullptr) {
                (void)UnregisterPowerSettingNotification(vw->power_note);
                vw->power_note = nullptr;
            }
            if (vw->clip_listening) {
                (void)RemoveClipboardFormatListener(hwnd);
                vw->clip_listening = false;
            }
            rs_win_info_close();
            rs_win_guest_help_close();
            rs_sub_viewers_close_all(vw);
            rs_viewer_release_capture(vw);
            rs_viewer_clear_kbd_hook(vw);
            if (vw->sess != nullptr) {
                rs_win_session_stop(vw->sess);
                vw->sess = nullptr;
            }
            rs_viewer_teardown_d3d11(vw);
            if (vw->canvas_hwnd != nullptr) {
                DestroyWindow(vw->canvas_hwnd);
                vw->canvas_hwnd = nullptr;
            }
            if (vw->bg_brush != nullptr) {
                DeleteObject(vw->bg_brush);
                vw->bg_brush = nullptr;
            }
            if (vw->status_font != nullptr) {
                DeleteObject(vw->status_font);
                vw->status_font = nullptr;
            }
        }
        return 0;
    }
    if (vw->disconnecting) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_SYSCOMMAND: {
        UINT sc = (UINT)(wp & 0xFFF0u);
        switch (sc) {
        case ID_SYS_INFO: {
            RECT cr;
            GetClientRect(hwnd, &cr);
            rs_win_info_show(
                vw->app->hinst, hwnd, vw->sess, &vw->app->settings,
                vw->scale_mode, cr.right - cr.left, cr.bottom - cr.top,
                rs_win_get_dpi(hwnd), rs_viewer_renderer_name(vw));
            return 0;
        }
        case ID_SYS_MESSAGES:
            rs_win_log_show(vw->app->hinst, nullptr);
            return 0;
        case ID_SYS_SETTINGS: {
            rs_viewer_modal_enter(vw);
            bool ok = rs_win_settings_dialog(vw->app->hinst, hwnd, &vw->app->settings);
            if (!rs_viewer_modal_leave(vw)) return 0;
            if (ok) {
                (void)rs_save_config_to_disk(vw->app);
                rs_viewer_apply_settings_change(vw);
            }
            return 0;
        }
        case ID_SYS_FULLSCREEN:
            rs_viewer_set_fullscreen(vw, !vw->fullscreen);
            return 0;
        case ID_SYS_CAD:
            rs_viewer_send_ctrl_alt_del(vw);
            return 0;
        case ID_SYS_REDRAW:
            rs_viewer_redraw_guest(vw);
            return 0;
        case ID_SYS_CANCEL_XFER:
            if (vw->sess != nullptr) rs_win_session_cancel_xfers(vw->sess);
            return 0;
        case ID_SYS_GUEST_HELP:
            rs_win_guest_help_show(vw->app->hinst, nullptr, vw->sess, &vw->app->settings);
            return 0;
        case ID_SYS_RECEIVED:
            (void)rs_viewer_open_received_dir(vw);
            return 0;
        case ID_SYS_USB:
            rs_viewer_modal_enter(vw);
            rs_win_usb_dialog(vw->app->hinst, hwnd, vw->sess);
            (void)rs_viewer_modal_leave(vw);
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_DPICHANGED: {
        int new_dpi = HIWORD(wp);
        const RECT *sug = (const RECT *)lp;
        if (!vw->fullscreen && sug != nullptr) {
            SetWindowPos(
                hwnd, nullptr,
                sug->left, sug->top,
                sug->right - sug->left, sug->bottom - sug->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (vw->tb_slit != nullptr && vw->tb_hwnd != nullptr) {
            LRESULT dummy = 0;
            slit_gui_handle_msg(vw->tb_slit, vw->tb_hwnd, WM_DPICHANGED, wp, lp, &dummy);
        }
        if (vw->status_font != nullptr) {
            DeleteObject(vw->status_font);
            vw->status_font = nullptr;
        }
        vw->status_font = rs_win_create_ui_font_pt(new_dpi, 11, false);
        rs_viewer_layout_toolbar(vw);
        rs_tb_sync_tooltips(vw);
        rs_viewer_sync_scrollbars(vw);
        rs_viewer_sync_info_ctx(vw);
        vw->cursor_gen = 0u;
        PostMessageW(hwnd, WM_APP_CURSOR_READY, 0, 0);
        if (vw->scale_mode == RS_SCALE_AUTO_RESIZE &&
            !vw->app->settings.force_resolution &&
            vw->app->settings.hidpi_sync != RS_HIDPI_SYNC_CLIENT_ONLY) {
            SetTimer(hwnd, IDT_AUTO_RESIZE, 250u, nullptr);
        }
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_SIZING:
        if (vw != nullptr && rs_viewer_on_sizing(vw, (int)wp, (RECT *)lp)) return TRUE;
        break;

    case WM_SIZE:
        rs_viewer_layout_toolbar(vw);
        rs_viewer_sync_scrollbars(vw);
        rs_viewer_sync_info_ctx(vw);
        if (wp == SIZE_MINIMIZED) {
            rs_viewer_release_capture(vw);
        } else if (vw->captured) {
            rs_viewer_sync_mouse_capture(vw);
        }
        if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution) {
            SetTimer(hwnd, IDT_AUTO_RESIZE, 300u, nullptr);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOVE:
    case WM_DISPLAYCHANGE:
        if (vw->captured && !IsIconic(hwnd)) {
            rs_viewer_sync_mouse_capture(vw);
        }
        if (msg == WM_DISPLAYCHANGE) rs_viewer_repaint_all(vw);
        break;

    case WM_DWMCOMPOSITIONCHANGED:
        rs_viewer_repaint_all(vw);
        break;

    case WM_POWERBROADCAST:
        /* Monitor on or dimmed again, or resumed from sleep: the swap chain may have lost the picture
         * while the guest sends nothing new, so present it again. */
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
            rs_viewer_repaint_all(vw);
        } else if (wp == PBT_POWERSETTINGCHANGE && lp != 0) {
            const POWERBROADCAST_SETTING *ps = (const POWERBROADCAST_SETTING *)lp;
            DWORD state = 0u;
            if (IsEqualGUID(&ps->PowerSetting, &k_rs_console_display_state) && ps->DataLength >= sizeof(DWORD)) {
                memcpy(&state, ps->Data, sizeof(state));
                if (state != 0u) rs_viewer_repaint_all(vw);
            }
        }
        return TRUE;

    case WM_ENTERMENULOOP:
    case WM_CANCELMODE:
        rs_viewer_release_capture(vw);
        break;

    case WM_HSCROLL:
    case WM_VSCROLL: {
        bool horiz = (msg == WM_HSCROLL);
        SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_ALL };
        if (GetScrollInfo(hwnd, horiz ? SB_HORZ : SB_VERT, &si)) {
            int pos = si.nPos;
            int step = rs_win_scale_px(32, rs_win_get_dpi(hwnd));
            if (step < 1) step = 1;
            switch (LOWORD(wp)) {
            case SB_LINELEFT:      pos -= step; break;
            case SB_LINERIGHT:     pos += step; break;
            case SB_PAGELEFT:      pos -= (int)si.nPage; break;
            case SB_PAGERIGHT:     pos += (int)si.nPage; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: pos = si.nTrackPos; break;
            default: break;
            }
            int max_pos = si.nMax - (int)si.nPage + 1;
            if (max_pos < 0) max_pos = 0;
            if (pos < 0) pos = 0;
            if (pos > max_pos) pos = max_pos;
            if (horiz) vw->scroll_x = pos;
            else vw->scroll_y = pos;
            si.fMask = SIF_POS;
            si.nPos = pos;
            SetScrollInfo(hwnd, horiz ? SB_HORZ : SB_VERT, &si, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT cr;
        GetClientRect(hwnd, &cr);
        int cw = cr.right - cr.left;
        int ch = cr.bottom - cr.top;
        HBRUSH bg = (vw->bg_brush != nullptr) ? vw->bg_brush : (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (bg != nullptr) {
            wchar_t s_msg[384] = L"Waiting for guest display...";
            rs_win_session_phase_t ph = RS_SESS_CONNECTING;
            if (vw->sess != nullptr) {
                ph = rs_win_session_get_status(vw->sess, s_msg, 384u);
            }
            uint32_t gw = 0u, gh = 0u;
            bool has_frame = vw->sess != nullptr && ph != RS_SESS_ERROR && rs_win_session_has_frame(vw->sess);
            rs_head_state_t head = has_frame ? rs_win_session_head_state(vw->sess, rs_viewer_shown_monitor(vw)) : RS_HEAD_NO_SURFACE;
            if (has_frame && (int)head != vw->last_head) {
                static const char *const k_head_names[] = { "no surface", "off", "changing", "shown" };
                if (vw->last_head >= 0 || head != RS_HEAD_SHOWN) {
                    rs_win_log_appendf_utf8("INFO", "[Display] Guest monitor 1: %s", k_head_names[(int)head & 3]);
                }
                vw->last_head = (int)head;
            }
            if (ph != RS_SESS_CONNECTED) vw->last_head = -1;     /* a new connection starts over */
            if (!has_frame && ph == RS_SESS_CONNECTED && vw->last_head >= 0) {
                /* A guest whose display sleeps may destroy its screen and make it again later. */
                wcscpy(s_msg, L"The guest has no screen now (its display may be asleep).\r\n"
                              L"Press Shift in this window to wake it.");
            }
            if (has_frame && head == RS_HEAD_OFF) {
                wcscpy(s_msg, L"The guest turned its display off (power saving).\r\n"
                              L"Press Shift in this window to wake it.");
            } else if (has_frame && head == RS_HEAD_CHANGING) {
                wcscpy(s_msg, L"The guest display is changing...");
            }
            if (vw->sess != nullptr) {
                uint32_t keeps = rs_win_session_primary_keeps(vw->sess);
                if (keeps != vw->keeps_seen) {
                    vw->keeps_seen = keeps;
                    rs_win_log_append_utf8("INFO", "[Display] The guest made its screen again (often after its "
                                           "display slept); the last picture is kept. If parts look stale, "
                                           "use M > Redraw Guest Screen");
                }
            }
            bool blank = has_frame && head == RS_HEAD_SHOWN && rs_win_session_primary_blank(vw->sess);
            if (blank) {
                ULONGLONG now = GetTickCount64();
                if (vw->blank_since == 0u) vw->blank_since = now;
                ULONGLONG waited = now - vw->blank_since;
                if (waited < RS_BLANK_NOTE_MS) {
                    wcscpy(s_msg, L"The guest display is changing...");
                    SetTimer(hwnd, IDT_BLANK, (UINT)(RS_BLANK_NOTE_MS - waited) + 10u, nullptr);
                } else {
                    if (!vw->blank_logged) {
                        vw->blank_logged = true;
                        rs_win_log_append_utf8("INFO", "[Display] The guest made a new screen and has not drawn it "
                                               "(often after its display slept)");
                    }
                    wcscpy(s_msg, L"The guest made a new screen (often after its display slept)\r\n"
                                  L"and has not drawn it yet.\r\n"
                                  L"If it stays black: M > Redraw Guest Screen.");
                }
            } else if (vw->blank_since != 0u && has_frame && head == RS_HEAD_SHOWN) {
                if (vw->blank_logged) rs_win_log_append_utf8("INFO", "[Display] The guest drew its screen again");
                vw->blank_since = 0u;
                vw->blank_logged = false;
                KillTimer(hwnd, IDT_BLANK);
            }
            if (has_frame && head == RS_HEAD_SHOWN && !blank &&
                rs_viewer_guest_size(vw, &gw, &gh)) {
                rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cw, ch, gw, gh);
                RECT dst = { vp.dst_rect.left, vp.dst_rect.top, vp.dst_rect.right, vp.dst_rect.bottom };
                RECT src = { vp.src_rect.left, vp.src_rect.top, vp.src_rect.right, vp.src_rect.bottom };
                bool presented_d3d = false;
                int canvas_y = rs_viewer_top_inset(vw);
                int canvas_h = ch - canvas_y;
                if (vw->app->settings.renderer != RS_RENDERER_GDI &&
                    !vw->d3d_failed && vw->canvas_hwnd != nullptr && cw > 0 && canvas_h > 0) {
                    if (vw->d3d == nullptr) {
                        char rdesc[64] = { 0 };
                        vw->d3d = rs_win_d3d11_create(
                            vw->canvas_hwnd, vw->app->alloc, rdesc, sizeof(rdesc));
                        if (vw->d3d != nullptr) {
                            rs_win_log_appendf_utf8("INFO", "[Renderer] Active backend: %s", rdesc);
                            rs_viewer_sync_info_ctx(vw);
                        } else {
                            vw->d3d_failed = true;
                            rs_win_log_append_utf8("WARN", "[Renderer] D3D11 unavailable, falling back to GDI");
                            rs_viewer_sync_info_ctx(vw);
                        }
                    }
                    if (vw->d3d != nullptr) {
                        rs_viewer_place_canvas(vw, canvas_y, cw, canvas_h);
                        RECT cdst = {
                            dst.left, dst.top - canvas_y, dst.right, dst.bottom - canvas_y,
                        };
                        presented_d3d = rs_win_session_present_monitor_d3d11(
                            vw->sess, rs_viewer_shown_monitor(vw), vw->d3d, src, cdst, cw, canvas_h, vp.crisp_nearest);
                        if (presented_d3d && rs_win_d3d11_occluded(vw->d3d)) {
                            if (!vw->occluded_logged) {
                                vw->occluded_logged = true;
                                rs_win_log_append_utf8("INFO", "[Renderer] Picture not shown (monitor off, locked or "
                                                       "covered): shown again when visible");
                            }
                            SetTimer(hwnd, IDT_REPRESENT, 250u, nullptr);
                        } else if (presented_d3d) {
                            vw->d3d_resets = 0u;         /* counts losses in a row, not per session */
                            if (vw->occluded_logged) {
                                vw->occluded_logged = false;
                                rs_win_log_append_utf8("INFO", "[Renderer] Picture shown again");
                            }
                        }
                        if (!presented_d3d) {
                            bool lost = rs_win_d3d11_lost(vw->d3d);
                            rs_viewer_teardown_d3d11(vw);
                            if (lost && vw->d3d_resets < RS_D3D_RESETS_MAX) {
                                ++vw->d3d_resets;
                                rs_win_log_appendf_utf8("INFO", "[Renderer] D3D11 device lost (display sleep or "
                                                        "driver reset): making a new one (%u)", (unsigned)vw->d3d_resets);
                                InvalidateRect(hwnd, nullptr, FALSE);   /* the next paint creates it */
                            } else if (rs_win_session_head_state(vw->sess, rs_viewer_shown_monitor(vw)) != RS_HEAD_SHOWN) {
                                InvalidateRect(hwnd, nullptr, FALSE);   /* the guest changed mode meanwhile */
                            } else {
                                vw->d3d_failed = true;
                                rs_win_log_append_utf8("WARN", "[Renderer] D3D11 present failed, falling back to GDI");
                                rs_viewer_sync_info_ctx(vw);
                            }
                        }
                    }
                } else if (vw->canvas_hwnd != nullptr && IsWindowVisible(vw->canvas_hwnd)) {
                    ShowWindow(vw->canvas_hwnd, SW_HIDE);
                }
                if (!presented_d3d) {
                    RECT r_top = { 0, 0, cw, dst.top };
                    RECT r_bot = { 0, dst.bottom, cw, ch };
                    RECT r_l = { 0, dst.top, dst.left, dst.bottom };
                    RECT r_r = { dst.right, dst.top, cw, dst.bottom };
                    if (r_top.bottom > r_top.top) FillRect(hdc, &r_top, bg);
                    if (r_bot.bottom > r_bot.top) FillRect(hdc, &r_bot, bg);
                    if (r_l.right > r_l.left) FillRect(hdc, &r_l, bg);
                    if (r_r.right > r_r.left) FillRect(hdc, &r_r, bg);
                    uint32_t smon = rs_viewer_shown_monitor(vw);
                    if (smon == 0u) {
                        (void)rs_win_session_paint_surface_ex(vw->sess, hdc, src, dst, vp.crisp_nearest);
                    } else {
                        (void)rs_win_session_paint_monitor(vw->sess, smon, hdc, src, dst, vp.crisp_nearest);
                    }
                }
            } else {
                if (vw->canvas_hwnd != nullptr && IsWindowVisible(vw->canvas_hwnd)) {
                    ShowWindow(vw->canvas_hwnd, SW_HIDE);
                }
                FillRect(hdc, &cr, bg);
                int top_pad = rs_viewer_top_inset(vw);
                int dpi = rs_win_get_dpi(hwnd);
                int pad_x = rs_win_scale_px(24, dpi);
                RECT tr = { pad_x, top_pad, cw - pad_x, ch };
                if (tr.right > tr.left && tr.bottom > tr.top) {
                    HFONT font = (vw->status_font != nullptr)
                        ? vw->status_font
                        : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                    HGDIOBJ old_f = SelectObject(hdc, font);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, RGB(230, 232, 238));
                    wchar_t full_msg[512];
                    if (ph == RS_SESS_ERROR) {
                        _snwprintf(full_msg, 512u,
                                   L"%ls\r\n\r\nSee the Messages & Log window for details.",
                                   s_msg);
                    } else {
                        _snwprintf(full_msg, 512u, L"%ls", s_msg);
                    }
                    full_msg[511] = L'\0';
                    RECT calc = tr;
                    int th = DrawTextW(hdc, full_msg, -1, &calc, DT_CALCRECT | DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
                    RECT draw_r = tr;
                    int avail = tr.bottom - tr.top;
                    if (th < avail) {
                        draw_r.top = tr.top + (avail - th) / 2;
                    }
                    DrawTextW(hdc, full_msg, -1, &draw_r, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
                    SelectObject(hdc, old_f);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_APP_FRAME_READY: {
        /* Re-arm first: the notice is edge-triggered, and if only a successful
         * paint re-armed it, one skipped paint would freeze the picture. */
        rs_win_session_ack_frame(vw->sess, (uint32_t)wp);
        if (wp > 0) {
            rs_sub_viewers_invalidate(vw, wp);
            if (rs_viewer_shown_monitor(vw) != 0u && rs_viewer_shown_display_id(vw) == (uint8_t)wp) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        uint32_t gw = 0u, gh = 0u;
        if (vw->sess != nullptr && rs_viewer_guest_size(vw, &gw, &gh)) {
            if (gw != vw->last_gw || gh != vw->last_gh) {
                vw->last_gw = gw;
                vw->last_gh = gh;
                rs_viewer_update_title(vw);
                rs_viewer_sync_scrollbars(vw);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        rs_sub_viewers_invalidate(vw, 0);
        return 0;
    }

    case WM_APP_MONITORS_CHANGED:
        rs_sub_viewers_sync(vw);
        rs_viewer_sync_info_ctx(vw);
        rs_viewer_update_title(vw);
        rs_viewer_sync_scrollbars(vw);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_VIDEO_STUCK:
        rs_viewer_note_video(vw, (uint8_t)wp);
        return 0;

    case WM_APP_MOUSE_MODE:
        rs_viewer_sync_mouse_capture(vw);
        return 0;

    case WM_APP_TOGGLE_CAPTURE:
        rs_viewer_update_capture(vw, !vw->captured);
        if (!vw->captured && vw->fullscreen && !vw->app->settings.toolbar_handle) {
            vw->tb_floating_vis = true;
            vw->tb_by_handle = false;
            rs_viewer_layout_toolbar(vw);
            SetTimer(vw->hwnd, IDT_TB_AUTOHIDE, 150u, nullptr);
        }
        return 0;

    case WM_APP_TOGGLE_FULLSCREEN:
        rs_viewer_set_fullscreen(vw, !vw->fullscreen);
        return 0;

    case WM_APP_TB_HANDLE_CLOSE:
        if (vw->tb_by_handle && vw->tb_floating_vis) rs_viewer_handle_open_bar(vw, false);
        return 0;

    case WM_APP_SEND_CAD:
        rs_viewer_send_ctrl_alt_del(vw);
        return 0;

    case WM_APP_CURSOR_READY: {
        uint32_t cursor_dpi = (vw->app->settings.hidpi_sync == RS_HIDPI_SYNC_LOGICAL)
            ? (uint32_t)rs_win_get_dpi(hwnd) : 96u;
        if (vw->sess != nullptr &&
            rs_win_session_sync_cursor(vw->sess, &vw->cursor_gen, &vw->guest_cursor, &vw->cursor_visible, cursor_dpi)) {
            POINT pt;
            if (GetCursorPos(&pt) && WindowFromPoint(pt) == hwnd) {
                SendMessageW(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            }
        }
        return 0;
    }

    case WM_APP_SESSION_STATE:
        if ((rs_win_session_phase_t)wp == RS_SESS_ERROR &&
            vw->app->settings.log_auto_open_on_error && !vw->error_log_opened) {
            vw->error_log_opened = true;
            rs_win_log_show(vw->app->hinst, nullptr);
        }
        if ((rs_win_session_phase_t)wp != RS_SESS_CONNECTED) rs_viewer_note_close(vw);
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
        rs_tb_sync_tooltips(vw);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_CLIPBOARD_DATA:
        rs_viewer_apply_guest_clipboard(vw);
        return 0;

    case WM_APP_XFER_UPDATE:
        return 0;

    case WM_APP_XFER_ASK: {
        rs_win_dl_prompt_t pr = { 0 };
        if (vw->sess != nullptr && rs_win_session_peek_download_prompt(vw->sess, &pr)) {
            wchar_t wname[RS_PROFILE_CA_CAP] = { 0 };
            rs_utf8_to_wide(pr.filename, wname, RS_PROFILE_CA_CAP);
            wchar_t text[512] = { 0 };
            _snwprintf(
                text, 512u,
                L"The remote guest wants to send a file to this computer:\r\n\r\n"
                L"  File: %ls\r\n"
                L"  Size: %llu bytes\r\n\r\n"
                L"Accept and save to your Downloads folder?",
                wname, (unsigned long long)pr.bytes_total);
            text[511] = L'\0';
            rs_viewer_modal_enter(vw);
            bool yes = rs_win_ask_yes_no(hwnd, L"RubraSpice - Incoming Guest File", text, true);
            bool still_alive = rs_viewer_modal_leave(vw);
            if (!still_alive) return 0;
            if (vw->sess != nullptr) {
                rs_win_session_respond_download_prompt(vw->sess, pr.id, yes);
            }
        }
        return 0;
    }

    case WM_CLIPBOARDUPDATE:
        rs_viewer_handle_clipboard_update(vw);
        return 0;

    case WM_DROPFILES: {
        HDROP hd = (HDROP)wp;
        UINT cnt = DragQueryFileW(hd, 0xFFFFFFFFu, nullptr, 0u);
        UINT queued = 0u;
        UINT failed = 0u;
        for (UINT i = 0u; i < cnt; ++i) {
            wchar_t path[1024] = { 0 };
            if (DragQueryFileW(hd, i, path, 1024u) == 0u) {
                ++failed;
                continue;
            }
            DWORD attrs = GetFileAttributesW(path);
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                ++failed;
                rs_win_log_append_utf8("WARN", "[Xfer] Drop skipped: file not accessible");
            } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                ++failed;
                rs_win_log_append_utf8("WARN", "[Xfer] Drop skipped: folders are not supported (drop files)");
            } else if (vw->sess != nullptr && !vw->disconnecting &&
                       rs_win_session_upload_file(vw->sess, path)) {
                ++queued;
            } else {
                ++failed;
            }
        }
        DragFinish(hd);
        if (queued > 0u) {
            rs_win_log_appendf_utf8(
                "INFO", "[Xfer] Drop: %u file(s) queued for upload to the guest", (unsigned)queued);
        }
        if (failed > 0u || queued > 0u) {
            rs_win_log_show(vw->app->hinst, nullptr);
        }
        return 0;
    }

    case WM_TIMER:
        if (wp == IDT_TB_AUTOHIDE && !vw->tb_pinned && vw->tb_floating_vis && !vw->tb_by_handle &&
            vw->tb_slit != nullptr) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                RECT cr;
                GetClientRect(hwnd, &cr);
                int tb_h = 0;
                rs_viewer_toolbar_band(vw, nullptr, &tb_h, nullptr);
                int pad_y = rs_win_scale_px(16, rs_win_get_dpi(hwnd));
                if (pt.x < 0 || pt.x >= cr.right || pt.y < 0 || pt.y > tb_h + pad_y) {
                    vw->tb_floating_vis = false;
                    rs_viewer_layout_toolbar(vw);
                    KillTimer(hwnd, IDT_TB_AUTOHIDE);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        } else if (wp == IDT_BLANK) {
            KillTimer(hwnd, IDT_BLANK);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == IDT_REDRAW) {
            KillTimer(hwnd, IDT_REDRAW);
            if (vw->sess != nullptr && vw->redraw_w != 0u) {
                rs_win_session_send_monitors_config(vw->sess, vw->redraw_w, vw->redraw_h);
                rs_win_log_appendf_utf8("INFO", "[Display] Redraw Guest Screen: back to %ux%u",
                                        (unsigned)vw->redraw_w, (unsigned)vw->redraw_h);
            }
            vw->redraw_w = vw->redraw_h = 0u;
        } else if (wp == IDT_REPRESENT) {
            if (vw->d3d == nullptr || rs_win_d3d11_shown_again(vw->d3d)) {
                KillTimer(hwnd, IDT_REPRESENT);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wp == IDT_AUTO_RESIZE) {
            KillTimer(hwnd, IDT_AUTO_RESIZE);
            if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution &&
                vw->sess != nullptr && rs_viewer_single_monitor(vw)) {
                RECT cr;
                GetClientRect(hwnd, &cr);
                int cw = cr.right - cr.left;
                int ch = (cr.bottom - cr.top) - rs_viewer_top_inset(vw);
                if (cw > 0 && ch > 0) {
                    uint32_t tw = 0u, th = 0u;
                    rs_compute_guest_target_resolution(
                        vw->app->settings.hidpi_sync, cw, ch,
                        (uint32_t)rs_win_get_dpi(hwnd), &tw, &th);
                    uint32_t gw = 0u, gh = 0u;
                    if (tw >= RS_FORCED_W_MIN && th >= RS_FORCED_H_MIN &&
                        (!rs_viewer_guest_size(vw, &gw, &gh) ||
                         gw != tw || gh != th)) {
                        rs_win_session_send_monitors_config(vw->sess, tw, th);
                    }
                }
            }
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && vw->sess != nullptr) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                uint32_t gw = 0u, gh = 0u;
                if (rs_viewer_guest_size(vw, &gw, &gh)) {
                    RECT cr;
                    GetClientRect(hwnd, &cr);
                    rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cr.right, cr.bottom, gw, gh);
                    if (pt.x >= vp.dst_rect.left && pt.x < vp.dst_rect.right &&
                        pt.y >= vp.dst_rect.top && pt.y < vp.dst_rect.bottom) {
                        if (!vw->cursor_visible) {
                            SetCursor(nullptr);
                        } else if (vw->guest_cursor != nullptr) {
                            SetCursor(vw->guest_cursor);
                        } else {
                            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                        }
                        return TRUE;
                    }
                }
            }
        }
        break;

    case WM_INPUT:
        rs_viewer_handle_raw_input(vw, lp);
        break;

    case WM_MOUSEMOVE:
        rs_viewer_forward_mouse_move(vw, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
        return 0;

    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        SetFocus(hwnd);
        if (vw->tb_by_handle && vw->tb_floating_vis) {
            rs_viewer_handle_open_bar(vw, false);
            vw->tb_swallow_up = true;
            return 0;
        }
        int cx = (int)(short)LOWORD(lp);
        int cy = (int)(short)HIWORD(lp);
        rs_viewer_forward_mouse_move(vw, cx, cy);
        uint8_t btn = rs_vk_to_mouse_button(msg, wp);
        if (vw->sess != nullptr && btn != RS_SPICE_MOUSE_BUTTON_INVALID) {
            rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_MOUSE_PRESS, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
    case WM_XBUTTONUP: {
        if (vw->tb_swallow_up) {
            vw->tb_swallow_up = false;
            return 0;
        }
        uint8_t btn = rs_vk_to_mouse_button(msg, wp);
        if (vw->sess != nullptr && btn != RS_SPICE_MOUSE_BUTTON_INVALID) {
            rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (vw->sess != nullptr && delta != 0) {
            uint8_t btn = (delta > 0) ? RS_SPICE_MOUSE_BUTTON_UP : RS_SPICE_MOUSE_BUTTON_DOWN;
            rs_win_input_cmd_t pcmd = { .kind = RS_INP_CMD_MOUSE_PRESS, .u8 = btn };
            rs_win_input_cmd_t rcmd = { .kind = RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &pcmd);
            rs_win_session_enqueue_input(vw->sess, &rcmd);
        }
        return 0;
    }

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (ctrl && alt) {
            if (wp == VK_F12) {
                rs_viewer_update_capture(vw, !vw->captured);
                return 0;
            }
            if (wp == VK_RETURN) {
                rs_viewer_set_fullscreen(vw, !vw->fullscreen);
                return 0;
            }
            if (wp == VK_END || wp == VK_INSERT) {
                rs_viewer_send_ctrl_alt_del(vw);
                return 0;
            }
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_F4 && !vw->captured && !vw->fullscreen) {
            break; /* Allow normal Alt+F4 close when uncaptured in windowed mode */
        }
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_DOWN, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_KEYUP:
    case WM_SYSKEYUP: {
        if (msg == WM_SYSKEYUP && wp == VK_F4 && !vw->captured && !vw->fullscreen) break;
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_UP, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_SETFOCUS:
        rs_viewer_sync_kbd_hook(vw);
        rs_viewer_sync_mouse_capture(vw);
        return 0;

    case WM_KILLFOCUS:
        /* Ignore focus moving to our own child toolbar/handle so clicks don't drop Passthrough Input. */
        if ((HWND)wp != vw->tb_hwnd && (HWND)wp != vw->tb_handle) {
            rs_viewer_release_capture(vw);
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            rs_viewer_release_capture(vw);
        } else {
            rs_viewer_sync_kbd_hook(vw);
            rs_viewer_sync_mouse_capture(vw);
        }
        break;

    case WM_CLOSE:
        rs_viewer_close_to_list(vw);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void rs_viewer_theme_changed(HWND hwnd, const slit_gui_native_look *look, void *user) {
    (void)hwnd;
    (void)look;
    const rs_viewer_win_t *vw = user;
    /* Windows tells only top-level windows of the change; the toolbar is a child. */
    if (vw->tb_slit != nullptr) (void)slit_gui_set_theme(vw->tb_slit, SLIT_GUI_THEME_SYSTEM);
    if (vw->tb_handle != nullptr) InvalidateRect(vw->tb_handle, nullptr, FALSE);
    if (vw->note_hwnd != nullptr) InvalidateRect(vw->note_hwnd, nullptr, FALSE);
}

bool rs_win_viewer_open(
    rs_win_app_t *app,
    const rs_profile_t *prof,
    proven_u8str_view_t username_utf8,
    proven_u8str_view_t password_utf8,
    proven_u8str_view_t tunnel_pw_utf8,
    rs_spice_auth_mode_t auth_mode) {
    if (app == nullptr || prof == nullptr || app->viewer != nullptr) return false;
    static bool cls_reg = false;
    static const wchar_t k_vcls[] = L"RubraSpiceViewer";
    static const wchar_t k_tcls[] = L"RubraSpiceToolbar";
    static const wchar_t k_ccls[] = L"RubraSpiceCanvas";
    if (!cls_reg) {
        WNDCLASSEXW vwc = {
            .cbSize = sizeof(vwc),
            .lpfnWndProc = rs_viewer_wndproc,
            .hInstance = app->hinst,
            .hIcon = rs_win_load_app_icon(app->hinst, false),
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_vcls,
            .hIconSm = rs_win_load_app_icon(app->hinst, true),
        };
        if (RegisterClassExW(&vwc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        WNDCLASSW twc = {
            .lpfnWndProc = rs_tb_wndproc,
            .hInstance = app->hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_tcls,
        };
        if (RegisterClassW(&twc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        WNDCLASSW cwc = {
            .lpfnWndProc = rs_canvas_wndproc,
            .hInstance = app->hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_ccls,
        };
        if (RegisterClassW(&cwc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        if (!rs_viewer_handle_register(app->hinst)) return false;
        cls_reg = true;
    }

    proven_result_mem_mut_t vm = app->alloc.alloc_fn(app->alloc.ctx, sizeof(rs_viewer_win_t), 8u);
    if (!proven_is_ok(vm.err)) return false;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)vm.value.ptr;
    memset(vw, 0, sizeof(*vw));
    vw->app = app;
    vw->last_head = -1;
    vw->tb_pinned = app->settings.toolbar_pinned;
    vw->scale_mode = app->settings.scale_mode;
    vw->cursor_visible = true;
    vw->bg_brush = CreateSolidBrush(RGB(18, 20, 24));
    rs_utf8_to_wide(prof->name, vw->prof_name, RS_PROFILE_NAME_CAP);

    HWND ref_hwnd = (app->conn_win != nullptr) ? slit_gui_hwnd(app->conn_win) : nullptr;
    int odpi = rs_win_get_dpi(ref_hwnd != nullptr ? ref_hwnd : GetDesktopWindow());
    int vx = CW_USEDEFAULT, vy = CW_USEDEFAULT;
    int vw_w = rs_win_scale_px(1040, odpi);
    int vw_h = rs_win_scale_px(680, odpi);
    RECT wa = { 0 };
    bool have_wa = false;
    if (ref_hwnd != nullptr) {
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        HMONITOR mon = MonitorFromWindow(ref_hwnd, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(mon, &mi)) {
            wa = mi.rcWork;
            have_wa = true;
        }
    }
    if (!have_wa && SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        have_wa = true;
    }
    if (have_wa) {
        int aw = wa.right - wa.left;
        int ah = wa.bottom - wa.top;
        int pad = rs_win_scale_px(40, odpi);
        if (vw_w > aw - pad) vw_w = aw - pad;
        if (vw_h > ah - pad) vw_h = ah - pad;
        if (vw_w < rs_win_scale_px(320, odpi)) vw_w = aw;
        if (vw_h < rs_win_scale_px(240, odpi)) vw_h = ah;
        vx = wa.left + (aw - vw_w) / 2;
        vy = wa.top + (ah - vw_h) / 2;
    }

    vw->hwnd = CreateWindowExW(
        0, k_vcls, L"RubraSpice", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        vx, vy, vw_w, vw_h,
        nullptr, nullptr, app->hinst, vw);
    if (vw->hwnd == nullptr) {
        if (vw->bg_brush != nullptr) {
            DeleteObject(vw->bg_brush);
            vw->bg_brush = nullptr;
        }
        app->alloc.free_fn(app->alloc.ctx, vw);
        return false;
    }
    int vdpi = rs_win_get_dpi(vw->hwnd);
    vw->status_font = rs_win_create_ui_font_pt(vdpi, 11, false);
    rs_viewer_update_title(vw);

    HMENU sys_menu = GetSystemMenu(vw->hwnd, FALSE);
    if (sys_menu != nullptr) {
        AppendMenuW(sys_menu, MF_SEPARATOR, 0u, nullptr);
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_INFO, L"Session Info...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_MESSAGES, L"Messages & Log...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_SETTINGS, L"Global Settings...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_FULLSCREEN, L"Toggle Fullscreen (Ctrl+Alt+Enter)");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_CAD, L"Send Ctrl+Alt+Del");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_REDRAW, L"Redraw Guest Screen");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_USB, L"USB Devices...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_GUEST_HELP, L"Guest Setup Help...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_RECEIVED, L"Open Received Files Folder");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_CANCEL_XFER, L"Cancel Active Transfer");
    }

    DragAcceptFiles(vw->hwnd, TRUE);
    vw->power_note = RegisterPowerSettingNotification(vw->hwnd, &k_rs_console_display_state,
                                                      DEVICE_NOTIFY_WINDOW_HANDLE);
    vw->clip_listening = (AddClipboardFormatListener(vw->hwnd) != FALSE);

    vw->canvas_hwnd = CreateWindowExW(
        0, k_ccls, L"", WS_CHILD | WS_CLIPSIBLINGS,
        0, rs_win_scale_px(30, vdpi), vw_w, vw_h,         /* moved under the toolbar band by the first layout */
        vw->hwnd, nullptr, app->hinst, nullptr);

    vw->tb_hwnd = CreateWindowExW(
        0, k_tcls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, vw_w, rs_win_scale_px(42, vdpi), vw->hwnd, nullptr, app->hinst, nullptr);
    if (vw->tb_hwnd != nullptr) {
        SetWindowLongPtrW(vw->tb_hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        slit_gui_desc tbd = {
            .kind = SLIT_GUI_CHILD,
            .describe = rs_tb_describe,
            .on_event = rs_tb_on_event,
            .user = vw,
            .owner = vw->hwnd,
            /* TOUCH: rows of at least 26 DIPs for a finger; its larger padding is moved out of
             * sight by rs_viewer_toolbar_band(). */
            .flags = SLIT_GUI_TOUCH | SLIT_GUI_TIGHT | SLIT_GUI_UNICODE_GLYPHS,
            .font_dip = 12,
            .edit_lines = 0,
        };
        (void)slit_gui_attach(vw->tb_hwnd, &tbd, &vw->tb_slit);
        rs_viewer_handle_create(vw);
        /* light or dark (R3.22): the title bar here, the toolbar by itself, the handle in its paint */
        const slit_gui_native_desc theme = {
            .flags = SLIT_GUI_NATIVE_TITLE, .changed = rs_viewer_theme_changed, .user = vw,
        };
        (void)slit_gui_native_attach(vw->hwnd, &theme);

        vw->tb_tooltip = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            vw->hwnd, nullptr, app->hinst, nullptr);
        if (vw->tb_tooltip != nullptr) {
            SendMessageW(vw->tb_tooltip, TTM_SETMAXTIPWIDTH, 0, rs_win_scale_px(380, vdpi));
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 300);
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 25000);
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_RESHOW, 100);
            if (vw->tb_slit != nullptr) {
                (void)slit_gui_box_rect(vw->tb_slit, ID_TB_KEY, 0, &vw->tb_key_rect);
                (void)slit_gui_box_rect(vw->tb_slit, ID_TB_CLIP, 0, &vw->tb_clip_rect);
                (void)slit_gui_box_rect(vw->tb_slit, ID_TB_SHARE, 0, &vw->tb_share_rect);
            }

            TOOLINFOW ti_key = {
                .cbSize = sizeof(ti_key),
                .uFlags = TTF_SUBCLASS,
                .hwnd = vw->tb_hwnd,
                .uId = (UINT_PTR)ID_TB_KEY,
                .rect = vw->tb_key_rect,
                .lpszText = (LPWSTR)k_key_tooltip,
            };
            SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti_key);

            TOOLINFOW ti_clip = {
                .cbSize = sizeof(ti_clip),
                .uFlags = TTF_SUBCLASS,
                .hwnd = vw->tb_hwnd,
                .uId = (UINT_PTR)ID_TB_CLIP,
                .rect = vw->tb_clip_rect,
                .lpszText = vw->tb_clip_tip,
            };
            SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti_clip);

            TOOLINFOW ti_share = {
                .cbSize = sizeof(ti_share),
                .uFlags = TTF_SUBCLASS,
                .hwnd = vw->tb_hwnd,
                .uId = (UINT_PTR)ID_TB_SHARE,
                .rect = vw->tb_share_rect,
                .lpszText = vw->tb_share_tip,
            };
            SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti_share);

            const struct { int id; const wchar_t *text; } static_tips[] = {
                { ID_TB_FULL, k_full_tooltip },
                { ID_TB_HELP, k_help_tooltip },
                { ID_TB_DISCONNECT, k_disconnect_tooltip },
                { ID_TB_SIZE, k_size_tooltip },
                { ID_TB_MENU, k_menu_tooltip },
                { ID_TB_FIT, k_fit_tooltip },
            };
            for (size_t i = 0u; i < sizeof(static_tips) / sizeof(static_tips[0]); ++i) {
                TOOLINFOW ti = {
                    .cbSize = sizeof(ti),
                    .uFlags = TTF_SUBCLASS,
                    .hwnd = vw->tb_hwnd,
                    .uId = (UINT_PTR)static_tips[i].id,
                    .lpszText = (LPWSTR)static_tips[i].text,
                };
                if (vw->tb_slit != nullptr) {
                    (void)slit_gui_box_rect(vw->tb_slit, static_tips[i].id, 0, &ti.rect);
                }
                SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
            }
        }
    }

    if (!proven_is_ok(rs_win_session_start(
            vw->hwnd,
            prof,
            username_utf8,
            password_utf8,
            tunnel_pw_utf8,
            auth_mode,
            !prof->use_tls,
            &app->settings,
            &vw->sess))) {
        rs_viewer_close_to_list(vw);
        return false;
    }

    app->viewer = vw;
    rs_viewer_layout_toolbar(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    rs_viewer_detach_host_ime(vw->hwnd);   /* after the children exist: IACE_CHILDREN covers them */
    ShowWindow(vw->hwnd, SW_SHOW);
    UpdateWindow(vw->hwnd);
    if (app->settings.capture_on_connect) {
        rs_viewer_update_capture(vw, true);
    }
    return true;
}

#endif /* _WIN32 */
