/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_log.h"
#include "win_modal.h"
#include "win_resources.h"
#include "slit_gui.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RS_LOG_BUF_CAP     = 131072u, /* 256 KiB of UTF-16 text */
    RS_LOG_ID_EDIT     = 4001,
    RS_LOG_ID_COPY     = 4002,
    RS_LOG_ID_CLEAR    = 4003,
    WM_APP_LOG_SYNC    = (WM_APP + 50),
};

static SRWLOCK          g_log_lock = SRWLOCK_INIT;
static volatile LONG    g_log_state = 0; /* 0 = uninit, 1 = active, 2 = shutdown */
static wchar_t         *g_log_buf = nullptr;
static size_t           g_log_len = 0u;
static HWND             g_log_hwnd = nullptr;
static HWND             g_log_edit = nullptr;
static HWND             g_log_btn_copy = nullptr;
static HWND             g_log_btn_clear = nullptr;
static HFONT            g_log_mono_font = nullptr;
static HFONT            g_log_ui_font = nullptr;
static volatile LONG    g_log_sync_pending = 0;
static bool             g_log_cls_reg = false;

static void rs_log_ensure_init(void) {
    if (InterlockedCompareExchange(&g_log_state, 0, 0) == 0) {
        rs_win_log_init();
    }
}

void rs_win_log_init(void) {
    AcquireSRWLockExclusive(&g_log_lock);
    if (InterlockedCompareExchange(&g_log_state, 0, 0) == 0) {
        g_log_buf = (wchar_t *)calloc(RS_LOG_BUF_CAP, sizeof(wchar_t));
        g_log_len = 0u;
        if (g_log_buf != nullptr) {
            InterlockedExchange(&g_log_state, 1);
        }
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

void rs_win_log_shutdown(void) {
    if (InterlockedCompareExchange(&g_log_state, 2, 1) != 1 &&
        InterlockedCompareExchange(&g_log_state, 0, 0) != 2) {
        InterlockedExchange(&g_log_state, 2);
    }
    rs_win_log_close_window();
    AcquireSRWLockExclusive(&g_log_lock);
    free(g_log_buf);
    g_log_buf = nullptr;
    g_log_len = 0u;
    g_log_hwnd = nullptr;
    g_log_edit = nullptr;
    ReleaseSRWLockExclusive(&g_log_lock);
}

static void rs_log_sync_edit_text(void) {
    InterlockedExchange(&g_log_sync_pending, 0);
    if (InterlockedCompareExchange(&g_log_state, 0, 0) != 1 ||
        g_log_edit == nullptr || !IsWindow(g_log_edit)) {
        return;
    }

    AcquireSRWLockShared(&g_log_lock);
    if (InterlockedCompareExchange(&g_log_state, 0, 0) != 1 || g_log_buf == nullptr) {
        ReleaseSRWLockShared(&g_log_lock);
        return;
    }
    size_t len = g_log_len;
    wchar_t *snap = (wchar_t *)malloc((len + 1u) * sizeof(wchar_t));
    if (snap != nullptr) {
        if (len > 0u) {
            memcpy(snap, g_log_buf, len * sizeof(wchar_t));
        }
        snap[len] = L'\0';
    }
    ReleaseSRWLockShared(&g_log_lock);

    if (snap != nullptr) {
        SetWindowTextW(g_log_edit, snap);
        SendMessageW(g_log_edit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageW(g_log_edit, EM_SCROLLCARET, 0, 0);
        free(snap);
    }
}

static void rs_log_append_raw_w(const wchar_t *entry, size_t entry_len) {
    if (entry == nullptr || entry_len == 0u) return;

    HWND notify_win = nullptr;
    AcquireSRWLockExclusive(&g_log_lock);
    if (InterlockedCompareExchange(&g_log_state, 0, 0) != 1 || g_log_buf == nullptr) {
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    if (entry_len >= RS_LOG_BUF_CAP) {
        entry_len = RS_LOG_BUF_CAP - 1u;
    }
    if (g_log_len + entry_len >= RS_LOG_BUF_CAP) {
        size_t need = (g_log_len + entry_len + 1u) - RS_LOG_BUF_CAP;
        size_t drop = need;
        /* Advance drop to just after a newline boundary so partial lines aren't left at top */
        while (drop < g_log_len && g_log_buf[drop] != L'\n') {
            ++drop;
        }
        if (drop < g_log_len && g_log_buf[drop] == L'\n') {
            ++drop;
        }
        if (drop >= g_log_len) {
            g_log_len = 0u;
        } else {
            memmove(g_log_buf, g_log_buf + drop, (g_log_len - drop) * sizeof(wchar_t));
            g_log_len -= drop;
        }
    }
    memcpy(g_log_buf + g_log_len, entry, entry_len * sizeof(wchar_t));
    g_log_len += entry_len;
    g_log_buf[g_log_len] = L'\0';
    notify_win = g_log_hwnd;
    ReleaseSRWLockExclusive(&g_log_lock);

    if (notify_win != nullptr && IsWindow(notify_win)) {
        if (InterlockedExchange(&g_log_sync_pending, 1) == 0) {
            if (!PostMessageW(notify_win, WM_APP_LOG_SYNC, 0, 0)) {
                InterlockedExchange(&g_log_sync_pending, 0);
            }
        }
    }
}

void rs_win_log_append_w(const wchar_t *level, const wchar_t *msg) {
    rs_log_ensure_init();
    if (msg == nullptr) msg = L"";
    if (level == nullptr || level[0] == L'\0') level = L"INFO";

    SYSTEMTIME st = { 0 };
    GetLocalTime(&st);

    wchar_t line[1024];
    int head = _snwprintf(
        line, 1024u,
        L"[%02u-%02u-%02u %02u:%02u:%02u] [%ls] ",
        (unsigned)(st.wYear % 100u),
        (unsigned)st.wMonth,
        (unsigned)st.wDay,
        (unsigned)st.wHour,
        (unsigned)st.wMinute,
        (unsigned)st.wSecond,
        level);
    if (head < 0) return;

    size_t pos = (size_t)head;
    if (pos > 1000u) pos = 1000u;

    for (size_t i = 0u; msg[i] != L'\0' && pos + 3u < 1024u; ++i) {
        wchar_t c = msg[i];
        if (c == L'\r' || c == L'\n') {
            if (pos > (size_t)head && line[pos - 1u] != L' ') {
                line[pos++] = L' ';
            }
        } else {
            line[pos++] = c;
        }
    }
    line[pos++] = L'\r';
    line[pos++] = L'\n';
    line[pos] = L'\0';

    rs_log_append_raw_w(line, pos);
}

void rs_win_log_append_utf8(const char *level, const char *utf8_msg) {
    wchar_t wlvl[32] = L"INFO";
    wchar_t wmsg[768] = { 0 };
    if (level != nullptr && level[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, level, -1, wlvl, 32);
        wlvl[31] = L'\0';
    }
    if (utf8_msg != nullptr && utf8_msg[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, utf8_msg, -1, wmsg, 768);
        wmsg[767] = L'\0';
    }
    rs_win_log_append_w(wlvl, wmsg);
}

void rs_win_log_appendf_utf8(const char *level, const char *fmt, ...) {
    if (fmt == nullptr) return;
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1u] = '\0';
    rs_win_log_append_utf8(level, buf);
}

void rs_win_log_clear(void) {
    if (InterlockedCompareExchange(&g_log_state, 0, 0) != 1) return;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_buf != nullptr) {
        g_log_buf[0] = L'\0';
    }
    g_log_len = 0u;
    HWND hwnd = g_log_hwnd;
    ReleaseSRWLockExclusive(&g_log_lock);

    if (hwnd != nullptr && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_APP_LOG_SYNC, 0, 0);
    }
}

static void rs_log_copy_all_to_clipboard(HWND hwnd) {
    if (InterlockedCompareExchange(&g_log_state, 0, 0) != 1) return;
    AcquireSRWLockShared(&g_log_lock);
    size_t len = g_log_len;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (len + 1u) * sizeof(wchar_t));
    if (hg != nullptr) {
        wchar_t *dst = (wchar_t *)GlobalLock(hg);
        if (dst != nullptr) {
            if (len > 0u && g_log_buf != nullptr) {
                memcpy(dst, g_log_buf, len * sizeof(wchar_t));
            }
            dst[len] = L'\0';
            GlobalUnlock(hg);
        } else {
            GlobalFree(hg);
            hg = nullptr;
        }
    }
    ReleaseSRWLockShared(&g_log_lock);

    if (hg != nullptr) {
        if (OpenClipboard(hwnd)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, hg) == nullptr) {
                GlobalFree(hg);
            }
            CloseClipboard();
        } else {
            GlobalFree(hg);
        }
    }
}

static void rs_log_layout_children(HWND hwnd) {
    if (hwnd == nullptr) return;
    RECT cr = { 0 };
    GetClientRect(hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    int dpi = rs_win_get_dpi(hwnd);
    int margin = rs_win_scale_px(8, dpi);
    int bar_h = rs_win_scale_px(28, dpi);
    int btn_w = rs_win_scale_px(88, dpi);

    int edit_h = ch - margin * 3 - bar_h;
    if (edit_h < 40) edit_h = 40;
    int edit_w = cw - margin * 2;
    if (edit_w < 80) edit_w = 80;

    if (g_log_edit != nullptr) {
        MoveWindow(g_log_edit, margin, margin, edit_w, edit_h, TRUE);
    }
    int btn_y = margin * 2 + edit_h;
    if (g_log_btn_copy != nullptr) {
        MoveWindow(g_log_btn_copy, margin, btn_y, btn_w, bar_h, TRUE);
    }
    if (g_log_btn_clear != nullptr) {
        MoveWindow(g_log_btn_clear, margin * 2 + btn_w, btn_y, btn_w, bar_h, TRUE);
    }
}

static LRESULT CALLBACK rs_log_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        rs_log_layout_children(hwnd);
        return 0;

    case WM_DPICHANGED: {
        int new_dpi = HIWORD(wp);
        const RECT *sug = (const RECT *)lp;
        if (sug != nullptr) {
            SetWindowPos(
                hwnd, nullptr,
                sug->left, sug->top,
                sug->right - sug->left, sug->bottom - sug->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        HFONT stock_gui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT new_mono = rs_win_create_ui_font_pt(new_dpi, 10, true);
        HFONT new_ui = rs_win_create_ui_font_pt(new_dpi, 10, false);
        HFONT mono_f = (new_mono != nullptr) ? new_mono : stock_gui;
        HFONT ui_f = (new_ui != nullptr) ? new_ui : stock_gui;
        if (g_log_edit != nullptr) SendMessageW(g_log_edit, WM_SETFONT, (WPARAM)mono_f, TRUE);
        if (g_log_btn_copy != nullptr) SendMessageW(g_log_btn_copy, WM_SETFONT, (WPARAM)ui_f, TRUE);
        if (g_log_btn_clear != nullptr) SendMessageW(g_log_btn_clear, WM_SETFONT, (WPARAM)ui_f, TRUE);
        if (g_log_mono_font != nullptr) DeleteObject(g_log_mono_font);
        if (g_log_ui_font != nullptr) DeleteObject(g_log_ui_font);
        g_log_mono_font = new_mono;
        g_log_ui_font = new_ui;
        rs_log_layout_children(hwnd);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_APP_LOG_SYNC:
        rs_log_sync_edit_text();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case RS_LOG_ID_COPY:
            rs_log_copy_all_to_clipboard(hwnd);
            if (g_log_edit != nullptr) SetFocus(g_log_edit);
            return 0;
        case RS_LOG_ID_CLEAR:
            rs_win_log_clear();
            if (g_log_edit != nullptr) SetFocus(g_log_edit);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        InterlockedExchange(&g_log_sync_pending, 0);
        AcquireSRWLockExclusive(&g_log_lock);
        g_log_hwnd = nullptr;
        ReleaseSRWLockExclusive(&g_log_lock);
        g_log_edit = nullptr;
        g_log_btn_copy = nullptr;
        g_log_btn_clear = nullptr;
        return 0;

    case WM_NCDESTROY:
        if (g_log_mono_font != nullptr) {
            DeleteObject(g_log_mono_font);
            g_log_mono_font = nullptr;
        }
        if (g_log_ui_font != nullptr) {
            DeleteObject(g_log_ui_font);
            g_log_ui_font = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void rs_win_log_show(HINSTANCE hinst, HWND owner) {
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);
    rs_log_ensure_init();
    if (g_log_hwnd == nullptr || !IsWindow(g_log_hwnd)) {
        static const wchar_t k_cls[] = L"RubraSpiceLogWin";
        if (!g_log_cls_reg) {
            HICON big = rs_win_load_app_icon(hinst, false);
            HICON small = rs_win_load_app_icon(hinst, true);
            WNDCLASSEXW wc = {
                .cbSize = sizeof(wc),
                .lpfnWndProc = rs_log_wndproc,
                .hInstance = hinst,
                .hIcon = big,
                .hCursor = LoadCursorW(nullptr, IDC_ARROW),
                .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
                .lpszClassName = k_cls,
                .hIconSm = small,
            };
            if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                return;
            }
            g_log_cls_reg = true;
        }

        int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
        int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
        int ww = rs_win_scale_px(760, odpi);
        int wh = rs_win_scale_px(420, odpi);
        RECT wa = { 0 };
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            int aw = wa.right - wa.left;
            int ah = wa.bottom - wa.top;
            if (ww > aw - 40) ww = aw - 40;
            if (wh > ah - 40) wh = ah - 40;
            wx = wa.left + (aw - ww) / 2;
            wy = wa.top + (ah - wh) / 2;
        }

        HWND new_hwnd = CreateWindowExW(
            0, k_cls, L"RubraSpice - Messages & Log",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            wx, wy, ww, wh,
            owner, nullptr, hinst, nullptr);
        if (new_hwnd == nullptr) return;
        AcquireSRWLockExclusive(&g_log_lock);
        g_log_hwnd = new_hwnd;
        ReleaseSRWLockExclusive(&g_log_lock);

        int dpi = rs_win_get_dpi(g_log_hwnd);
        g_log_edit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            8, 8, ww - 32, wh - 90,
            g_log_hwnd, (HMENU)(INT_PTR)RS_LOG_ID_EDIT, hinst, nullptr);
        if (g_log_edit != nullptr) {
            SendMessageW(g_log_edit, EM_SETLIMITTEXT, (WPARAM)0x7FFFFFFEu, 0);
            g_log_mono_font = rs_win_create_ui_font(dpi, true);
            HFONT use_font = (g_log_mono_font != nullptr)
                ? g_log_mono_font
                : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            SendMessageW(g_log_edit, WM_SETFONT, (WPARAM)use_font, FALSE);
        }

        g_log_ui_font = rs_win_create_ui_font(dpi, false);
        HFONT ui_font = (g_log_ui_font != nullptr)
            ? g_log_ui_font
            : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        g_log_btn_copy = CreateWindowExW(
            0, L"BUTTON", L"Copy All",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            8, 8, 88, 28,
            g_log_hwnd, (HMENU)(INT_PTR)RS_LOG_ID_COPY, hinst, nullptr);
        g_log_btn_clear = CreateWindowExW(
            0, L"BUTTON", L"Clear",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            104, 8, 88, 28,
            g_log_hwnd, (HMENU)(INT_PTR)RS_LOG_ID_CLEAR, hinst, nullptr);
        if (g_log_btn_copy != nullptr) SendMessageW(g_log_btn_copy, WM_SETFONT, (WPARAM)ui_font, FALSE);
        if (g_log_btn_clear != nullptr) SendMessageW(g_log_btn_clear, WM_SETFONT, (WPARAM)ui_font, FALSE);

        rs_log_layout_children(g_log_hwnd);
        (void)slit_gui_native_attach(g_log_hwnd, nullptr);   /* light or dark (R3.22) */
    }

    rs_log_sync_edit_text();
    ShowWindow(g_log_hwnd, SW_SHOW);
    SetWindowPos(g_log_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(g_log_hwnd);
}

void rs_win_log_close_window(void) {
    AcquireSRWLockExclusive(&g_log_lock);
    HWND hw = g_log_hwnd;
    g_log_hwnd = nullptr;
    ReleaseSRWLockExclusive(&g_log_lock);
    if (hw != nullptr && IsWindow(hw)) {
        DestroyWindow(hw);
    }
}

#endif /* _WIN32 */
