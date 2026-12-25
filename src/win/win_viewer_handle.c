/* SPDX-License-Identifier: MIT */
/* The toolbar handle (R3.9): a small box that sits on one edge of the viewer when the toolbar
 * is not pinned. Drag it anywhere: on release it snaps to the nearest edge and keeps its place
 * along it (saved in rubraspice.ini). Tap it: the toolbar opens on that edge (a row on the top or
 * bottom, one column on the left or right); tap it again, tap elsewhere, or use a button, and
 * the toolbar closes. A finger cannot reach the 6 px mouse band at the top; this can. */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdlib.h>

enum {
    RS_TH_SIZE = 36,          /* DIPs: a fingertip */
    RS_TH_MARGIN = 2,         /* from the edge, and from an open bar */
    RS_TH_SLOP = 6,           /* movement below this is a tap, not a drag */
    RS_TH_ALPHA = 200,        /* translucent, so the guest under it stays readable */
};

static const wchar_t k_th_cls[] = L"RubraSpiceToolbarHandle";

static int rs_th_px(const rs_viewer_win_t *vw, int dip) {
    return rs_win_scale_px(dip, rs_win_get_dpi(vw->hwnd));
}

static void rs_th_paint(rs_viewer_win_t *vw, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT r;
    GetClientRect(hwnd, &r);
    slit_gui_native_look look = { 0 };       /* the toolbar's colours */
    (void)slit_gui_native_look_now(SLIT_GUI_THEME_SYSTEM, SLIT_GUI_PALETTE_INANIS, &look);
    HBRUSH face = CreateSolidBrush(vw->tb_floating_vis && vw->tb_by_handle ? look.raised : look.back);
    HBRUSH edge = CreateSolidBrush(look.line);
    HBRUSH ink = CreateSolidBrush(look.text);
    FillRect(dc, &r, edge);
    int b = rs_th_px(vw, 1);
    RECT in = { r.left + b, r.top + b, r.right - b, r.bottom - b };
    FillRect(dc, &in, face);
    /* three bars: "the toolbar is here" */
    int w = r.right - r.left, h = r.bottom - r.top;
    int lw = w / 2, lh = rs_th_px(vw, 2), gap = rs_th_px(vw, 5);
    for (int i = -1; i <= 1; ++i) {
        RECT l = { (w - lw) / 2, h / 2 + i * gap - lh / 2, (w - lw) / 2 + lw, h / 2 + i * gap - lh / 2 + lh };
        FillRect(dc, &l, ink);
    }
    DeleteObject(face);
    DeleteObject(edge);
    DeleteObject(ink);
    EndPaint(hwnd, &ps);
}

static int rs_th_clamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Snap to the nearest edge of the client area and keep the place along it. */
static void rs_th_snap(rs_viewer_win_t *vw, const RECT *hr) {
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    int cx = (hr->left + hr->right) / 2, cy = (hr->top + hr->bottom) / 2;
    int d[RS_TB_EDGE_COUNT] = { cy, cw - cx, ch - cy, cx };
    rs_tb_edge_t e = RS_TB_EDGE_TOP;
    for (int i = 1; i < (int)RS_TB_EDGE_COUNT; ++i) if (d[i] < d[e]) e = (rs_tb_edge_t)i;
    bool horiz = (e == RS_TB_EDGE_TOP || e == RS_TB_EDGE_BOTTOM);
    int along = horiz ? cx : cy, len = horiz ? cw : ch;
    rs_global_settings_t *st = &vw->app->settings;
    st->toolbar_handle_edge = e;
    st->toolbar_handle_pos = (uint32_t)rs_th_clamp((int)((long long)along * RS_TB_HANDLE_POS_MAX / len), 0, RS_TB_HANDLE_POS_MAX);
    (void)rs_save_config_to_disk(vw->app);
}

void rs_viewer_handle_open_bar(rs_viewer_win_t *vw, bool open) {
    if (vw == nullptr) return;
    if (open) {
        vw->tb_by_handle = true;
        vw->tb_floating_vis = true;
        KillTimer(vw->hwnd, IDT_TB_AUTOHIDE);
    } else {
        vw->tb_by_handle = false;
        vw->tb_floating_vis = false;
    }
    rs_viewer_layout_toolbar(vw);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
}

static LRESULT CALLBACK rs_th_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (vw == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        rs_th_paint(vw, hwnd);
        return 0;
    case WM_LBUTTONDOWN: {
        SetCapture(hwnd);
        vw->th_down = true;
        vw->th_drag = false;
        GetCursorPos(&vw->th_press);
        GetWindowRect(hwnd, &vw->th_start);
        MapWindowPoints(nullptr, vw->hwnd, (POINT *)&vw->th_start, 2);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!vw->th_down) return 0;
        POINT pt;
        GetCursorPos(&pt);
        int dx = pt.x - vw->th_press.x, dy = pt.y - vw->th_press.y;
        int slop = rs_th_px(vw, RS_TH_SLOP);
        if (!vw->th_drag && abs(dx) < slop && abs(dy) < slop) return 0;
        if (!vw->th_drag) {
            vw->th_drag = true;
            if (vw->tb_floating_vis && vw->tb_by_handle) rs_viewer_handle_open_bar(vw, false);
        }
        RECT cr;
        GetClientRect(vw->hwnd, &cr);
        int w = vw->th_start.right - vw->th_start.left, h = vw->th_start.bottom - vw->th_start.top;
        int x = rs_th_clamp(vw->th_start.left + dx, 0, cr.right - w);
        int y = rs_th_clamp(vw->th_start.top + dy, 0, cr.bottom - h);
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_LBUTTONUP: {
        bool was_drag = vw->th_drag;
        vw->th_down = false;
        vw->th_drag = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (was_drag) {
            RECT hr;
            GetWindowRect(hwnd, &hr);
            MapWindowPoints(nullptr, vw->hwnd, (POINT *)&hr, 2);
            rs_th_snap(vw, &hr);
            rs_viewer_layout_handle(vw);
        } else {
            rs_viewer_handle_open_bar(vw, !(vw->tb_floating_vis && vw->tb_by_handle));
        }
        SetFocus(vw->hwnd);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (vw->th_drag) {
            vw->th_drag = false;
            vw->th_down = false;
            rs_viewer_layout_handle(vw);
        }
        vw->th_down = false;
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, vw->th_drag ? IDC_SIZEALL : IDC_HAND));
        return TRUE;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool rs_viewer_handle_register(HINSTANCE hinst) {
    WNDCLASSW wc = {
        .lpfnWndProc = rs_th_wndproc,
        .hInstance = hinst,
        .hCursor = LoadCursorW(nullptr, IDC_HAND),
        .lpszClassName = k_th_cls,
    };
    return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

void rs_viewer_handle_create(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    int s = rs_th_px(vw, RS_TH_SIZE);
    vw->tb_handle = CreateWindowExW(WS_EX_LAYERED, k_th_cls, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                    0, 0, s, s, vw->hwnd, nullptr, vw->app->hinst, nullptr);
    if (vw->tb_handle == nullptr) {
        /* Without layering (should not happen on Windows 10/11): opaque. */
        vw->tb_handle = CreateWindowExW(0, k_th_cls, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                        0, 0, s, s, vw->hwnd, nullptr, vw->app->hinst, nullptr);
    } else {
        SetLayeredWindowAttributes(vw->tb_handle, 0, RS_TH_ALPHA, LWA_ALPHA);
    }
    if (vw->tb_handle != nullptr) SetWindowLongPtrW(vw->tb_handle, GWLP_USERDATA, (LONG_PTR)vw);
}

void rs_viewer_layout_handle(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_handle == nullptr || vw->hwnd == nullptr) return;
    const rs_global_settings_t *st = &vw->app->settings;
    if (!st->toolbar_handle || vw->tb_pinned) {
        ShowWindow(vw->tb_handle, SW_HIDE);
        return;
    }
    if (vw->th_drag) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right, ch = cr.bottom;
    int s = rs_th_px(vw, RS_TH_SIZE), m = rs_th_px(vw, RS_TH_MARGIN);
    rs_tb_edge_t e = st->toolbar_handle_edge;
    bool horiz = (e == RS_TB_EDGE_TOP || e == RS_TB_EDGE_BOTTOM);
    int len = horiz ? cw : ch;
    int along = (int)((long long)st->toolbar_handle_pos * len / RS_TB_HANDLE_POS_MAX);
    int a = rs_th_clamp(along - s / 2, m, len - s - m);
    /* An open bar on the same edge pushes the handle inward, so it stays visible to close it. */
    bool open = vw->tb_floating_vis && vw->tb_by_handle;
    int x = 0, y = 0;
    switch (e) {
    case RS_TB_EDGE_TOP:    x = a; y = open ? vw->tb_vis.bottom + m : m; break;
    case RS_TB_EDGE_BOTTOM: x = a; y = open ? vw->tb_vis.top - s - m : ch - s - m; break;
    case RS_TB_EDGE_LEFT:   y = a; x = open ? vw->tb_vis.right + m : m; break;
    case RS_TB_EDGE_RIGHT:
    default:                y = a; x = open ? vw->tb_vis.left - s - m : cw - s - m; break;
    }
    x = rs_th_clamp(x, 0, cw - s);
    y = rs_th_clamp(y, 0, ch - s);
    /* Above the canvas, below the toolbar. */
    HWND after = (vw->tb_hwnd != nullptr) ? vw->tb_hwnd : HWND_TOP;
    SetWindowPos(vw->tb_handle, after, x, y, s, s, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(vw->tb_handle, nullptr, FALSE);
}

#endif /* _WIN32 */
