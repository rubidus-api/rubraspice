/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_modal.h"

#include "rs_core.h"
#include "slit_gui.h"
#include <shellapi.h>
#include <string.h>

#include <stdio.h>

/* The dialog's button, or -2 when it could not be shown and a message box should be. */
static int rs_win_dialog(HWND owner, const slit_gui_dialog *d) {
    int r = slit_gui_ask(owner, d);
    /* -1 also means that the owner went away while it was open: then nothing more is asked. */
    return (r < 0 && (owner == nullptr || IsWindow(owner))) ? -2 : r;
}

void rs_win_tell(HWND owner, const wchar_t *title, const wchar_t *text, int style) {
    const slit_gui_dialog d = {
        .title = title, .text = text, .style = style, .palette = SLIT_GUI_PALETTE_INANIS, .width_dip = 420,
    };
    if (rs_win_dialog(owner, &d) == -2) {
        UINT icon = style == SLIT_GUI_ERROR ? MB_ICONERROR
                  : style == SLIT_GUI_WARN ? MB_ICONWARNING : MB_ICONINFORMATION;
        (void)MessageBoxW(owner, text, title, MB_OK | icon);
    }
}

bool rs_win_ask_yes_no(HWND owner, const wchar_t *title, const wchar_t *text, bool no_first) {
    static const wchar_t *const k_btns[] = { L"&Yes", L"&No" };
    const slit_gui_dialog d = {
        .title = title, .text = text, .buttons = k_btns, .count = 2, .def = no_first ? 1 : 0, .cancel = 1,
        .palette = SLIT_GUI_PALETTE_INANIS, .width_dip = 420,
    };
    int r = rs_win_dialog(owner, &d);
    if (r == -2) {
        return MessageBoxW(owner, text, title, MB_YESNO | MB_ICONQUESTION | (no_first ? MB_DEFBUTTON2 : 0u)) == IDYES;
    }
    return r == 0;
}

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
    _snwprintf(out, cap, L"RubraSpice %ls%ls%ls", ver, what != nullptr ? L" - " : L"", what != nullptr ? what : L"");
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

/* ---- UsbDk download guide (USB Devices... and Guest Setup Help) ---- */

/* The newest UsbDk release's x64 installer, and the release list for anything newer. The browser
 * downloads it; the user runs it. Kept current at release time by ops/scripts/usbdk-link.py
 * (scripts/dist.sh), which matches the newest assets as UsbDk_<ver>_x64.msi and rewrites every copy.
 * usbdk-link: tag v1.00-22, published 2020-03-17, checked 2026-12-18 */
const wchar_t k_rs_usbdk_msi_url[] = L"https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi";
const wchar_t k_rs_usbdk_url[] = L"https://github.com/daynix/UsbDk/releases/latest";

static bool rs_usbdk_copy_url(HWND hwnd) {
    size_t n = wcslen(k_rs_usbdk_msi_url) + 1u;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t));
    if (hg == nullptr) return false;
    wchar_t *p = (wchar_t *)GlobalLock(hg);
    if (p == nullptr) { GlobalFree(hg); return false; }
    memcpy(p, k_rs_usbdk_msi_url, n * sizeof(wchar_t));
    GlobalUnlock(hg);
    if (!OpenClipboard(hwnd)) { GlobalFree(hg); return false; }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_UNICODETEXT, hg) != nullptr;
    CloseClipboard();
    if (!ok) GlobalFree(hg);
    return ok;
}

void rs_win_show_usbdk_guide(HWND owner) {
    enum { DOWNLOAD, PAGE, COPY, CLOSE, COUNT };
    static const wchar_t *const k_btns[COUNT] = {
        L"Download UsbDk 1.0.22 (x64)", L"Release page", L"Copy address", L"Close",
    };
    const slit_gui_dialog d = {
        .title = L"RubraSpice - UsbDk Driver",
        .text =
            L"USB Devices needs the UsbDk driver on this PC\n\n"
            L"UsbDk is a free, open-source USB driver by Daynix (Apache-2.0). Install it on the PC that "
            L"runs RubraSpice, not in the guest:\n\n"
            L"1. Download the installer; your browser saves it. The release page has newer releases and "
            L"the one for 32-bit Windows.\n"
            L"2. Run the downloaded file and accept the administrator prompt; restart Windows if it asks.\n"
            L"3. Back in USB Devices, click Refresh.\n\n"
            L"https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi",
        .style = SLIT_GUI_HEADING, .buttons = k_btns, .count = COUNT, .def = DOWNLOAD, .cancel = CLOSE,
        .palette = SLIT_GUI_PALETTE_INANIS, .width_dip = 560,
    };
    int r = rs_win_dialog(owner, &d);
    if (r == -2) {
        (void)MessageBoxW(owner, d.text, d.title, MB_OK | MB_ICONINFORMATION);
        r = COPY;
    }
    if (r == DOWNLOAD || r == PAGE) {
        (void)ShellExecuteW(owner, L"open", r == PAGE ? k_rs_usbdk_url : k_rs_usbdk_msi_url, nullptr, nullptr, SW_SHOWNORMAL);
    } else if (r == COPY && !rs_usbdk_copy_url(owner)) {
        rs_win_tell(owner, d.title, L"Could not use the clipboard.", SLIT_GUI_WARN);
    }
}
