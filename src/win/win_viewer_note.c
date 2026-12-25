/* SPDX-License-Identifier: MIT */
/* A note over the bottom of the picture (R2.6): the server keeps sending a video this PC cannot decode,
 * so a part of the screen stands still while the rest works. A click takes the note away; it comes once
 * per connection. */
#ifdef _WIN32

#include "win_ui_internal.h"

#include "rs_video.h"

enum {
    RS_NOTE_WIDTH = 560,      /* DIPs, at most */
    RS_NOTE_PAD = 10,
    RS_NOTE_MARGIN = 8,
    RS_NOTE_ABOVE_HANDLE = 44, /* room for the toolbar handle on the bottom edge */
};

static const wchar_t k_note_cls[] = L"RubraSpiceVideoNote";

static HFONT rs_note_font(HWND hwnd) {
    return rs_win_create_ui_font(rs_win_get_dpi(hwnd), false);
}

static void rs_note_paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT r;
    GetClientRect(hwnd, &r);
    slit_gui_native_look look = { 0 };
    (void)slit_gui_native_look_now(SLIT_GUI_THEME_SYSTEM, SLIT_GUI_PALETTE_INANIS, &look);
    HBRUSH back = CreateSolidBrush(look.back), line = CreateSolidBrush(look.line);
    FillRect(dc, &r, back);
    FrameRect(dc, &r, line);
    DeleteObject(back);
    DeleteObject(line);
    wchar_t text[512];
    int n = GetWindowTextW(hwnd, text, 512);
    int pad = rs_win_scale_px(RS_NOTE_PAD, rs_win_get_dpi(hwnd));
    InflateRect(&r, -pad, -pad);
    HFONT font = rs_note_font(hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, look.text);
    DrawTextW(dc, text, n, &r, DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(font);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK rs_note_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        rs_note_paint(hwnd);
        return 0;
    case WM_LBUTTONUP:
        if (vw != nullptr) {
            HWND main = vw->hwnd;
            rs_viewer_note_close(vw);
            SetFocus(main);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void rs_viewer_note_close(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->note_hwnd == nullptr) return;
    HWND h = vw->note_hwnd;
    vw->note_hwnd = nullptr;
    DestroyWindow(h);
}

void rs_viewer_note_video(rs_viewer_win_t *vw, uint8_t codec) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->sess == nullptr || vw->disconnecting) return;
    if (rs_win_session_get_status(vw->sess, nullptr, 0u) != RS_SESS_CONNECTED) return;
    rs_viewer_note_close(vw);
    WNDCLASSW wc = {
        .lpfnWndProc = rs_note_wndproc,
        .hInstance = vw->app->hinst,
        .hCursor = LoadCursorW(nullptr, IDC_HAND),
        .lpszClassName = k_note_cls,
    };
    if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    wchar_t name[16] = { 0 }, text[512];
    rs_utf8_to_wide(rs_video_codec_name(codec), name, 16u);
    _snwprintf(text, 512u,
               L"A video stands still: the server sends %ls in a form Windows cannot decode (usually 4:4:4 color).\n"
               L"On the host, give QEMU the environment variable SPICE_CONVERTER_PREFERRED_FORMAT=I420, or allow "
               L"VP8 or MJPEG too. More in Guest Setup Help, page Messages & Log.\n"
               L"Click here to hide this.", name);
    text[511] = L'\0';
    vw->note_hwnd = CreateWindowExW(WS_EX_NOACTIVATE, k_note_cls, text, WS_CHILD | WS_CLIPSIBLINGS,
                                    0, 0, 0, 0, vw->hwnd, nullptr, vw->app->hinst, nullptr);
    if (vw->note_hwnd == nullptr) return;
    SetWindowLongPtrW(vw->note_hwnd, GWLP_USERDATA, (LONG_PTR)vw);
    rs_viewer_layout_toolbar(vw);            /* places the note, and the bar and the handle above it */
}

void rs_viewer_layout_note(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->note_hwnd == nullptr) return;
    int dpi = rs_win_get_dpi(vw->hwnd);
    int m = rs_win_scale_px(RS_NOTE_MARGIN, dpi), pad = rs_win_scale_px(RS_NOTE_PAD, dpi);
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int w = rs_win_scale_px(RS_NOTE_WIDTH, dpi);
    if (w > cr.right - 2 * m) w = cr.right - 2 * m;
    if (w <= 4 * pad) return;
    wchar_t text[512];
    int n = GetWindowTextW(vw->note_hwnd, text, 512);
    RECT t = { 0, 0, w - 2 * pad, 0 };
    HDC dc = GetDC(vw->note_hwnd);
    HFONT font = rs_note_font(vw->hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    DrawTextW(dc, text, n, &t, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, old);
    DeleteObject(font);
    ReleaseDC(vw->note_hwnd, dc);
    int h = t.bottom + 2 * pad;
    const rs_global_settings_t *st = &vw->app->settings;
    bool over_handle = st->toolbar_handle && !vw->tb_pinned && st->toolbar_handle_edge == RS_TB_EDGE_BOTTOM;
    int y = cr.bottom - h - (over_handle ? rs_win_scale_px(RS_NOTE_ABOVE_HANDLE, dpi) : m);
    /* Above the canvas, below the toolbar. */
    HWND after = (vw->tb_hwnd != nullptr) ? vw->tb_hwnd : HWND_TOP;
    SetWindowPos(vw->note_hwnd, after, (cr.right - w) / 2, y < 0 ? 0 : y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(vw->note_hwnd, nullptr, FALSE);
}

#endif /* _WIN32 */
