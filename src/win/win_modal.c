/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_modal.h"

#include "rs_core.h"

#include <stdio.h>

void rs_win_modal_run(HWND dlg, HWND owner, const bool *done_flag) {
    if (dlg == nullptr || done_flag == nullptr) return;

    if (owner != nullptr && IsWindow(owner)) {
        EnableWindow(owner, FALSE);
    }

    while (!(*done_flag) && IsWindow(dlg)) {
        MSG msg = { 0 };
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) {
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (owner != nullptr && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    if (IsWindow(dlg)) {
        DestroyWindow(dlg);
    }
}

bool rs_win_parse_u32_strict(
    const wchar_t *s,
    uint32_t min_val,
    uint32_t max_val,
    uint32_t *out_val) {
    if (s == nullptr || out_val == nullptr || s[0] == L'\0') {
        return false;
    }
    uint64_t acc = 0u;
    for (size_t i = 0u; s[i] != L'\0'; ++i) {
        wchar_t c = s[i];
        if (c < L'0' || c > L'9') {
            return false;
        }
        acc = acc * 10u + (uint64_t)(c - L'0');
        if (acc > (uint64_t)max_val) {
            return false;
        }
    }
    if (acc < (uint64_t)min_val) {
        return false;
    }
    *out_val = (uint32_t)acc;
    return true;
}

void rs_win_title_with_version(wchar_t *out, size_t cap, const wchar_t *what) {
    if (out == nullptr || cap == 0u) return;
    proven_u8str_view_t v = rs_version_string();
    wchar_t ver[32] = { 0 };
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)v.ptr, (int)v.size, ver, 31);
    ver[n > 0 ? n : 0] = L'\0';
    _snwprintf(out, cap, L"RubraSpice %ls%ls%ls", ver, what != nullptr ? L" \u2014 " : L"", what != nullptr ? what : L"");
    out[cap - 1u] = L'\0';
}

int rs_win_get_dpi(HWND hwnd) {
    typedef UINT (WINAPI *pfn_GetDpiForWindow_t)(HWND);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32 != nullptr) {
        union {
            FARPROC fp;
            pfn_GetDpiForWindow_t fn;
        } conv = { .fp = GetProcAddress(u32, "GetDpiForWindow") };
        if (conv.fn != nullptr && hwnd != nullptr) {
            UINT d = conv.fn(hwnd);
            if (d > 0u) return (d >= 96u) ? (int)d : 96;
        }
    }
    HDC dc = GetDC(hwnd);
    int dpi = (dc != nullptr) ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc != nullptr) ReleaseDC(hwnd, dc);
    return (dpi >= 96) ? dpi : 96;
}

int rs_win_scale_px(int px96, int dpi) {
    if (dpi <= 0) dpi = 96;
    return MulDiv(px96, dpi, 96);
}

HFONT rs_win_create_ui_font_pt(int dpi, int point_size, bool monospace) {
    if (dpi < 96) dpi = 96;
    if (point_size < 6) point_size = 6;
    if (monospace) {
        return CreateFontW(
            -MulDiv(point_size, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    }
    NONCLIENTMETRICSW nm = { .cbSize = sizeof(nm) };
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(nm), &nm, 0)) {
        LOGFONTW lf = nm.lfMessageFont;
        lf.lfHeight = -MulDiv(point_size, dpi, 72);
        lf.lfWidth = 0;
        lf.lfQuality = CLEARTYPE_QUALITY;
        HFONT f = CreateFontIndirectW(&lf);
        if (f != nullptr) return f;
    }
    return CreateFontW(
        -MulDiv(point_size, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

HFONT rs_win_create_ui_font(int dpi, bool monospace) {
    return rs_win_create_ui_font_pt(dpi, 10, monospace);
}

void rs_win_adjust_window_size(
    int client_w,
    int client_h,
    DWORD style,
    DWORD ex_style,
    int dpi,
    int *out_w,
    int *out_h) {
    if (out_w == nullptr || out_h == nullptr) return;
    if (dpi < 96) dpi = 96;
    RECT rc = { 0, 0, client_w, client_h };
    typedef BOOL (WINAPI *pfn_AdjustWindowRectExForDpi_t)(LPRECT, DWORD, BOOL, DWORD, UINT);
    BOOL ok = FALSE;
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32 != nullptr) {
        union {
            FARPROC fp;
            pfn_AdjustWindowRectExForDpi_t fn;
        } conv = { .fp = GetProcAddress(u32, "AdjustWindowRectExForDpi") };
        if (conv.fn != nullptr) {
            ok = conv.fn(&rc, style, FALSE, ex_style, (UINT)dpi);
        }
    }
    if (!ok) {
        AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    }
    *out_w = rc.right - rc.left;
    *out_h = rc.bottom - rc.top;
}

#endif /* _WIN32 */
