/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_modal.h"

#include "rs_core.h"
#include <commctrl.h>
#include <shellapi.h>
#include <string.h>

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

enum { RS_USBDK_BTN_OPEN = 101, RS_USBDK_BTN_COPY = 102 };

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

static HRESULT CALLBACK rs_usbdk_td_cb(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LONG_PTR ref) {
    (void)ref;
    if (msg == TDN_HYPERLINK_CLICKED) {
        /* Only our two addresses, whatever the href says. */
        const wchar_t *href = (const wchar_t *)lp;
        const wchar_t *url = (href != nullptr && wcscmp(href, L"msi") == 0) ? k_rs_usbdk_msi_url : k_rs_usbdk_url;
        (void)ShellExecuteW(hwnd, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
    } else if (msg == TDN_BUTTON_CLICKED && (int)wp == RS_USBDK_BTN_OPEN) {
        (void)ShellExecuteW(hwnd, L"open", k_rs_usbdk_msi_url, nullptr, nullptr, SW_SHOWNORMAL);
        return S_FALSE;                                   /* keep the guide open */
    } else if (msg == TDN_BUTTON_CLICKED && (int)wp == RS_USBDK_BTN_COPY) {
        bool ok = rs_usbdk_copy_url(hwnd);
        SendMessageW(hwnd, TDM_SET_ELEMENT_TEXT, TDE_FOOTER,
                     (LPARAM)(ok ? L"The address is on the clipboard." : L"Could not use the clipboard."));
        return S_FALSE;
    }
    return S_OK;
}

void rs_win_show_usbdk_guide(HWND owner) {
    static const TASKDIALOG_BUTTON k_btns[] = {
        { RS_USBDK_BTN_OPEN, L"Download UsbDk 1.0.22 (x64)" },
        { RS_USBDK_BTN_COPY, L"Copy the download address" },
    };
    TASKDIALOGCONFIG tc = {
        .cbSize = sizeof(tc),
        .hwndParent = owner,
        .dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW,
        .dwCommonButtons = TDCBF_CLOSE_BUTTON,
        .pszWindowTitle = L"RubraSpice - UsbDk Driver",
        .pszMainIcon = TD_INFORMATION_ICON,
        .pszMainInstruction = L"USB Devices needs the UsbDk driver on this PC",
        .pszContent =
            L"UsbDk is a free, open-source USB driver by Daynix (Apache-2.0). Install it on the PC that "
            L"runs RubraSpice, not in the guest:\n\n"
            L"1. Download the installer (your browser saves it):\n"
            L"    <a href=\"msi\">UsbDk_1.0.22_x64.msi</a> (the newest release, for 64-bit Windows)\n"
            L"    32-bit Windows or a newer release: <a href=\"page\">the UsbDk release page</a>\n"
            L"2. Run the downloaded file and accept the administrator prompt; restart Windows if it asks.\n"
            L"3. Back in USB Devices, click Refresh.",
        .cButtons = (UINT)(sizeof(k_btns) / sizeof(k_btns[0])),
        .pButtons = k_btns,
        .pszFooter = L"https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi",
        .pfCallback = rs_usbdk_td_cb,
    };
    /* Looked up at run time: TaskDialogIndirect exists only in common controls v6, and a static
     * import would stop the program from starting without it. */
    typedef HRESULT (WINAPI *pfn_td_t)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);
    HMODULE cc = GetModuleHandleW(L"comctl32.dll");
    pfn_td_t td = (cc != nullptr) ? (pfn_td_t)(void (*)(void))GetProcAddress(cc, "TaskDialogIndirect") : nullptr;
    if (td == nullptr || FAILED(td(&tc, nullptr, nullptr, nullptr))) {
        /* No v6 common controls: the same text and the address, to type or copy by hand. */
        (void)rs_usbdk_copy_url(owner);
        MessageBoxW(owner,
                    L"USB Devices needs the UsbDk driver on this PC (not in the guest).\r\n\r\n"
                    L"Download the installer (the address is on the clipboard):\r\n"
                    L"https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi\r\n"
                    L"Newer releases: https://github.com/daynix/UsbDk/releases/latest\r\n"
                    L"Run it, then click Refresh.",
                    L"RubraSpice - UsbDk Driver", MB_OK | MB_ICONINFORMATION);
    }
}
