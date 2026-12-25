/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>
#include <string.h>

static const wchar_t k_sub_viewer_cls[] = L"RubraSpiceSubViewer";

static rs_scale_mode_t rs_sub_effective_scale(rs_scale_mode_t m) {
    if (m == RS_SCALE_STRETCH || m == RS_SCALE_INTEGER) return m;
    return RS_SCALE_FIT;
}

static rs_viewport_layout_t rs_sub_layout_calc(
    const rs_sub_viewer_t *sv,
    int cw,
    int ch,
    uint32_t gw,
    uint32_t gh) {
    const rs_viewer_win_t *vw = sv->parent;
    rs_scale_mode_t mode = rs_sub_effective_scale(vw->scale_mode);
    rs_hidpi_sync_t sync = (vw->app != nullptr)
        ? vw->app->settings.hidpi_sync : RS_HIDPI_SYNC_LOGICAL;
    uint32_t dpi = (uint32_t)rs_win_get_dpi(sv->hwnd);
    return rs_compute_viewport_layout_dpi(
        mode, sync, cw, ch, gw, gh, 0, 0, 0, dpi);
}

static void rs_sub_update_title(rs_sub_viewer_t *sv, uint32_t gw, uint32_t gh) {
    if (sv == nullptr || sv->hwnd == nullptr || sv->parent == nullptr) return;
    wchar_t title[256];
    if (gw > 0u && gh > 0u) {
        _snwprintf(title, 256u, L"RubraSpice - %ls - Monitor %u (%ux%u)",
                   sv->parent->prof_name, (unsigned)(sv->mon_idx + 1u),
                   (unsigned)gw, (unsigned)gh);
    } else {
        _snwprintf(title, 256u, L"RubraSpice - %ls - Monitor %u",
                   sv->parent->prof_name, (unsigned)(sv->mon_idx + 1u));
    }
    title[255] = L'\0';
    SetWindowTextW(sv->hwnd, title);
}

static void rs_sub_forward_mouse_move(rs_sub_viewer_t *sv, int cx, int cy) {
    if (sv == nullptr || sv->parent == nullptr || sv->parent->sess == nullptr) return;
    rs_viewer_win_t *vw = sv->parent;
    rs_win_monitor_info_t mi = { 0 };
    if (!rs_win_session_get_monitor_info(vw->sess, sv->mon_idx, &mi) ||
        !mi.active || mi.width == 0u || mi.height == 0u) {
        return;
    }

    if (rs_win_session_is_abs_mouse(vw->sess)) {
        RECT cr;
        GetClientRect(sv->hwnd, &cr);
        rs_viewport_layout_t vp = rs_sub_layout_calc(sv, cr.right - cr.left, cr.bottom - cr.top,
                                                     mi.width, mi.height);
        uint32_t gx = 0u, gy = 0u;
        if (rs_map_client_to_guest_viewport(cx, cy, &vp, mi.width, mi.height, &gx, &gy)) {
            rs_win_input_cmd_t cmd = {
                .kind = RS_INP_CMD_MOUSE_POS,
                .u1 = gx,
                .u2 = gy,
                .u8 = mi.display_id,
            };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
    }
}

static LRESULT CALLBACK rs_sub_viewer_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_sub_viewer_t *sv = (rs_sub_viewer_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        sv = (rs_sub_viewer_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)sv);
        return 0;
    }
    if (sv == nullptr || sv->parent == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);

    rs_viewer_win_t *vw = sv->parent;
    switch (msg) {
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

        rs_win_monitor_info_t mi = { 0 };
        if (vw->sess != nullptr && !vw->disconnecting &&
            rs_win_session_get_monitor_info(vw->sess, sv->mon_idx, &mi) &&
            mi.active && mi.width > 0u && mi.height > 0u) {
            rs_viewport_layout_t vp = rs_sub_layout_calc(sv, cw, ch, mi.width, mi.height);
            RECT dst = { vp.dst_rect.left, vp.dst_rect.top, vp.dst_rect.right, vp.dst_rect.bottom };
            RECT src = { vp.src_rect.left, vp.src_rect.top, vp.src_rect.right, vp.src_rect.bottom };
            bool presented_d3d = false;
            if (vw->app != nullptr && vw->app->settings.renderer != RS_RENDERER_GDI &&
                !sv->d3d_failed && cw > 0 && ch > 0) {
                if (sv->d3d == nullptr) {
                    sv->d3d = rs_win_d3d11_create(hwnd, vw->app->alloc, nullptr, 0u);
                    if (sv->d3d == nullptr) sv->d3d_failed = true;
                }
                if (sv->d3d != nullptr) {
                    presented_d3d = rs_win_session_present_monitor_d3d11(
                        vw->sess, sv->mon_idx, sv->d3d, src, dst, cw, ch, vp.crisp_nearest);
                    if (presented_d3d && rs_win_d3d11_occluded(sv->d3d)) {
                        SetTimer(hwnd, IDT_REPRESENT, 250u, nullptr);
                    } else if (presented_d3d) {
                        sv->d3d_resets = 0u;
                    }
                    if (!presented_d3d) {
                        bool lost = rs_win_d3d11_lost(sv->d3d);
                        rs_win_d3d11_destroy(sv->d3d);
                        sv->d3d = nullptr;
                        if (lost && sv->d3d_resets < RS_D3D_RESETS_MAX) {
                            ++sv->d3d_resets;                 /* a new device on the next paint */
                            InvalidateRect(hwnd, nullptr, FALSE);
                        } else {
                            sv->d3d_failed = true;
                        }
                    }
                }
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
                if (!rs_win_session_paint_monitor(vw->sess, sv->mon_idx, hdc, src, dst, vp.crisp_nearest)) {
                    FillRect(hdc, &cr, bg);
                }
            }
        } else {
            FillRect(hdc, &cr, bg);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        if (r != nullptr) {
            SetWindowPos(
                hwnd, nullptr,
                r->left, r->top,
                r->right - r->left, r->bottom - r->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE:
        rs_sub_forward_mouse_move(sv, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
        return 0;

    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        SetFocus(hwnd);
        int cx = (int)(short)LOWORD(lp);
        int cy = (int)(short)HIWORD(lp);
        rs_sub_forward_mouse_move(sv, cx, cy);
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
        if (ctrl && alt && (wp == VK_END || wp == VK_INSERT)) {
            rs_viewer_send_ctrl_alt_del(vw);
            return 0;
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) {
            break;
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
        if (msg == WM_SYSKEYUP && wp == VK_F4) break;
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_UP, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (wp == IDT_REPRESENT && (sv->d3d == nullptr || rs_win_d3d11_shown_again(sv->d3d))) {
            KillTimer(hwnd, IDT_REPRESENT);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (sv->d3d != nullptr) {
            rs_win_d3d11_destroy(sv->d3d);
            sv->d3d = nullptr;
        }
        sv->hwnd = nullptr;
        sv->d3d_failed = false;
        sv->d3d_resets = 0u;
        sv->last_w = 0u;
        sv->last_h = 0u;
        sv->closing_programmatic = false;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool rs_sub_ensure_class(HINSTANCE hinst) {
    static bool reg = false;
    if (reg) return true;
    WNDCLASSW wc = {
        .lpfnWndProc = rs_sub_viewer_wndproc,
        .hInstance = hinst,
        .hCursor = LoadCursorW(nullptr, IDC_ARROW),
        .hbrBackground = nullptr,
        .lpszClassName = k_sub_viewer_cls,
    };
    if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    reg = true;
    return true;
}

void rs_sub_viewers_sync(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return;
    HINSTANCE hinst = (vw->app != nullptr && vw->app->hinst != nullptr)
        ? vw->app->hinst : GetModuleHandleW(nullptr);
    if (!rs_sub_ensure_class(hinst)) return;

    uint32_t max_m = 0u;
    uint32_t mon_count = rs_win_session_get_monitor_count(vw->sess, &max_m);
    if (mon_count > RS_WIN_MAX_MONITORS) mon_count = RS_WIN_MAX_MONITORS;

    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        uint32_t mon_idx = k + 1u;
        rs_sub_viewer_t *sv = &vw->sub_views[k];
        rs_win_monitor_info_t mi = { 0 };
        bool active = !(vw->app != nullptr && vw->app->settings.monitors_one_window) && (mon_idx < mon_count) &&
                      rs_win_session_get_monitor_info(vw->sess, mon_idx, &mi) &&
                      mi.active && mi.width > 0u && mi.height > 0u;
        if (active) {
            sv->parent = vw;
            sv->mon_idx = mon_idx;
            sv->display_id = mi.display_id;
            if (sv->hwnd == nullptr) {
                int dpi = rs_win_get_dpi(vw->hwnd);
                int cw = (int)mi.width;
                int ch = (int)mi.height;
                RECT wa = { 0, 0, 1280, 800 };
                HMONITOR hm = MonitorFromWindow(vw->hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mmi = { .cbSize = sizeof(mmi) };
                if (hm != nullptr && GetMonitorInfoW(hm, &mmi)) wa = mmi.rcWork;
                int max_w = ((wa.right - wa.left) * 85) / 100;
                int max_h = ((wa.bottom - wa.top) * 85) / 100;
                if (cw > max_w && max_w > 320) cw = max_w;
                if (ch > max_h && max_h > 240) ch = max_h;
                int ww = 0, wh = 0;
                rs_win_adjust_window_size(cw, ch, WS_OVERLAPPEDWINDOW, 0u, dpi, &ww, &wh);
                int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
                RECT pr = { 0 };
                if (GetWindowRect(vw->hwnd, &pr)) {
                    wx = pr.left + (int)((k + 1u) * 32u);
                    wy = pr.top + (int)((k + 1u) * 32u);
                }
                HWND sh = CreateWindowExW(
                    0u, k_sub_viewer_cls, L"RubraSpice",
                    WS_OVERLAPPEDWINDOW,
                    wx, wy, ww, wh,
                    nullptr, nullptr, hinst, sv);
                if (sh != nullptr) {
                    sv->hwnd = sh;
                    rs_viewer_detach_host_ime(sh);
                    sv->last_w = mi.width;
                    sv->last_h = mi.height;
                    rs_win_apply_window_icon(sh, hinst);
                    (void)slit_gui_native_attach(sh, &(slit_gui_native_desc){ .flags = SLIT_GUI_NATIVE_TITLE });
                    rs_sub_update_title(sv, mi.width, mi.height);
                    ShowWindow(sh, SW_SHOWNOACTIVATE);
                }
            } else if (mi.width != sv->last_w || mi.height != sv->last_h) {
                sv->last_w = mi.width;
                sv->last_h = mi.height;
                rs_sub_update_title(sv, mi.width, mi.height);
                InvalidateRect(sv->hwnd, nullptr, FALSE);
            }
        } else if (sv->hwnd != nullptr) {
            HWND old = sv->hwnd;
            sv->closing_programmatic = true;
            DestroyWindow(old);
            sv->hwnd = nullptr;
            sv->last_w = 0u;
            sv->last_h = 0u;
        }
    }
}

void rs_sub_viewers_invalidate(rs_viewer_win_t *vw, WPARAM wp) {
    if (vw == nullptr) return;
    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        rs_sub_viewer_t *sv = &vw->sub_views[k];
        if (sv->hwnd == nullptr) continue;
        if (wp == 0 || sv->display_id == (uint8_t)wp) {
            InvalidateRect(sv->hwnd, nullptr, FALSE);
        }
    }
}

void rs_sub_viewers_close_all(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    for (uint32_t k = 0u; k < RS_WIN_MAX_MONITORS - 1u; ++k) {
        rs_sub_viewer_t *sv = &vw->sub_views[k];
        if (sv->hwnd != nullptr) {
            HWND old = sv->hwnd;
            sv->closing_programmatic = true;
            DestroyWindow(old);
        }
        if (sv->d3d != nullptr) {
            rs_win_d3d11_destroy(sv->d3d);
            sv->d3d = nullptr;
        }
        memset(sv, 0, sizeof(*sv));
    }
}

void rs_viewer_request_monitor_count(rs_viewer_win_t *vw, uint32_t desired_count) {
    if (vw == nullptr || vw->sess == nullptr) return;
    uint32_t max_m = 1u;
    (void)rs_win_session_get_monitor_count(vw->sess, &max_m);
    if (max_m < 1u) max_m = 1u;
    if (max_m > RS_WIN_MAX_MONITORS) max_m = RS_WIN_MAX_MONITORS;
    if (desired_count < 1u) desired_count = 1u;
    if (desired_count > max_m) desired_count = max_m;

    uint32_t base_w = 1024u, base_h = 768u;
    if (!rs_win_session_get_surface_size(vw->sess, &base_w, &base_h) ||
        base_w < RS_FORCED_W_MIN || base_h < RS_FORCED_H_MIN) {
        if (vw->app != nullptr && vw->app->settings.force_resolution) {
            base_w = vw->app->settings.forced_width;
            base_h = vw->app->settings.forced_height;
        } else {
            base_w = 1280u;
            base_h = 720u;
        }
    }
    if (base_w > RS_FORCED_W_MAX) base_w = RS_FORCED_W_MAX;
    if (base_h > RS_FORCED_H_MAX) base_h = RS_FORCED_H_MAX;

    rs_vdagent_mon_cfg_t mons[RS_WIN_MAX_MONITORS];
    memset(mons, 0, sizeof(mons));
    int32_t cur_x = 0;
    for (uint32_t i = 0u; i < desired_count; ++i) {
        uint32_t mw = base_w;
        uint32_t mh = base_h;
        rs_win_monitor_info_t mi = { 0 };
        if (rs_win_session_get_monitor_info(vw->sess, i, &mi) &&
            mi.width >= RS_FORCED_W_MIN && mi.height >= RS_FORCED_H_MIN) {
            mw = mi.width;
            mh = mi.height;
        }
        mons[i].width = mw;
        mons[i].height = mh;
        mons[i].depth = 32u;
        mons[i].x = cur_x;
        mons[i].y = 0;
        cur_x += (int32_t)mw;
    }

    rs_win_session_send_monitors_config_multi(vw->sess, mons, (size_t)desired_count);
    rs_win_log_appendf_utf8("INFO", "[vdagent] Requested %u active monitor(s)", (unsigned)desired_count);
}

#endif /* _WIN32 */
