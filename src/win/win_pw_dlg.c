/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>

enum {
    IDC_AUTH_USER_EDIT = 100,
    IDC_AUTH_PW_EDIT   = 101,
    IDC_AUTH_SASL_CHK  = 102,
};

typedef struct {
    HWND     hwnd;
    HWND     lbl;
    HWND     user_lbl;
    HWND     user_edit;
    HWND     pw_lbl;
    HWND     edit;
    HWND     sasl_chk;
    HWND     ok_btn;
    HWND     cancel_btn;
    HFONT    ui_font;
    HFONT    hint_font;
    HFONT    edit_font;
    bool     accepted;
    bool     done;
    bool     prefer_sasl;
    wchar_t  user_buf[128];
    wchar_t  pw_buf[256];
} rs_pw_modal_t;

static void rs_pw_apply_layout(rs_pw_modal_t *m, int dpi) {
    if (m == nullptr) return;
    HFONT new_ui = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT new_hint = rs_win_create_ui_font_pt(dpi, 9, false);
    HFONT new_edit = rs_win_create_ui_font_pt(dpi, 11, false);
    HFONT f_ui = (new_ui != nullptr) ? new_ui : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT f_hint = (new_hint != nullptr) ? new_hint : f_ui;
    HFONT f_edit = (new_edit != nullptr) ? new_edit : f_ui;

    if (m->lbl != nullptr) {
        MoveWindow(m->lbl,
            rs_win_scale_px(18, dpi), rs_win_scale_px(14, dpi),
            rs_win_scale_px(384, dpi), rs_win_scale_px(22, dpi), TRUE);
        SendMessageW(m->lbl, WM_SETFONT, (WPARAM)f_ui, TRUE);
    }
    if (m->user_lbl != nullptr) {
        MoveWindow(m->user_lbl,
            rs_win_scale_px(18, dpi), rs_win_scale_px(42, dpi),
            rs_win_scale_px(384, dpi), rs_win_scale_px(20, dpi), TRUE);
        SendMessageW(m->user_lbl, WM_SETFONT, (WPARAM)f_hint, TRUE);
    }
    if (m->user_edit != nullptr) {
        MoveWindow(m->user_edit,
            rs_win_scale_px(18, dpi), rs_win_scale_px(64, dpi),
            rs_win_scale_px(384, dpi), rs_win_scale_px(28, dpi), TRUE);
        SendMessageW(m->user_edit, WM_SETFONT, (WPARAM)f_edit, TRUE);
    }
    if (m->pw_lbl != nullptr) {
        MoveWindow(m->pw_lbl,
            rs_win_scale_px(18, dpi), rs_win_scale_px(100, dpi),
            rs_win_scale_px(384, dpi), rs_win_scale_px(20, dpi), TRUE);
        SendMessageW(m->pw_lbl, WM_SETFONT, (WPARAM)f_hint, TRUE);
    }
    if (m->edit != nullptr) {
        MoveWindow(m->edit,
            rs_win_scale_px(18, dpi), rs_win_scale_px(122, dpi),
            rs_win_scale_px(384, dpi), rs_win_scale_px(28, dpi), TRUE);
        SendMessageW(m->edit, WM_SETFONT, (WPARAM)f_edit, TRUE);
    }
    if (m->sasl_chk != nullptr) {
        MoveWindow(m->sasl_chk,
            rs_win_scale_px(18, dpi), rs_win_scale_px(158, dpi),
            rs_win_scale_px(300, dpi), rs_win_scale_px(24, dpi), TRUE);
        SendMessageW(m->sasl_chk, WM_SETFONT, (WPARAM)f_ui, TRUE);
    }
    if (m->ok_btn != nullptr) {
        MoveWindow(m->ok_btn,
            rs_win_scale_px(200, dpi), rs_win_scale_px(190, dpi),
            rs_win_scale_px(96, dpi), rs_win_scale_px(32, dpi), TRUE);
        SendMessageW(m->ok_btn, WM_SETFONT, (WPARAM)f_ui, TRUE);
    }
    if (m->cancel_btn != nullptr) {
        MoveWindow(m->cancel_btn,
            rs_win_scale_px(306, dpi), rs_win_scale_px(190, dpi),
            rs_win_scale_px(96, dpi), rs_win_scale_px(32, dpi), TRUE);
        SendMessageW(m->cancel_btn, WM_SETFONT, (WPARAM)f_ui, TRUE);
    }

    if (m->ui_font != nullptr) {
        DeleteObject(m->ui_font);
    }
    if (m->hint_font != nullptr) {
        DeleteObject(m->hint_font);
    }
    if (m->edit_font != nullptr) {
        DeleteObject(m->edit_font);
    }
    m->ui_font = new_ui;
    m->hint_font = new_hint;
    m->edit_font = new_edit;
}

static LRESULT CALLBACK rs_pw_modal_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_pw_modal_t *m = (rs_pw_modal_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        m = (rs_pw_modal_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)m);
        return 0;
    }
    case WM_COMMAND: {
        int cid = LOWORD(wp);
        if (cid == IDOK && m != nullptr) {
            if (m->user_edit != nullptr) {
                GetWindowTextW(m->user_edit, m->user_buf, 128);
                SetWindowTextW(m->user_edit, L"");
            }
            if (m->edit != nullptr) {
                GetWindowTextW(m->edit, m->pw_buf, 256);
                SetWindowTextW(m->edit, L"");
            }
            if (m->sasl_chk != nullptr) {
                m->prefer_sasl = (SendMessageW(m->sasl_chk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            }
            m->accepted = true;
            m->done = true;
            return 0;
        }
        if (cid == IDCANCEL && m != nullptr) {
            m->accepted = false;
            m->done = true;
            return 0;
        }
        break;
    }
    case WM_DPICHANGED:
        if (m != nullptr) {
            int new_dpi = HIWORD(wp);
            const RECT *r = (const RECT *)lp;
            if (r != nullptr) {
                SetWindowPos(
                    hwnd, nullptr,
                    r->left, r->top,
                    r->right - r->left, r->bottom - r->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            rs_pw_apply_layout(m, new_dpi);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    case WM_CLOSE:
        if (m != nullptr) {
            m->accepted = false;
            m->done = true;
        }
        return 0;
    case WM_DESTROY:
        if (m != nullptr) {
            if (m->user_edit != nullptr && IsWindow(m->user_edit)) {
                SetWindowTextW(m->user_edit, L"");
            }
            if (m->edit != nullptr && IsWindow(m->edit)) {
                SetWindowTextW(m->edit, L"");
            }
            if (!m->done) {
                m->accepted = false;
                m->done = true;
            }
        }
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool rs_prompt_password_modal(
    HINSTANCE hinst,
    HWND owner,
    const wchar_t *host_label,
    char *out_user_utf8,
    size_t user_cap,
    char *out_pw_utf8,
    size_t pw_cap,
    bool *out_prefer_sasl) {
    if (out_user_utf8 != nullptr && user_cap > 0u) out_user_utf8[0] = '\0';
    if (out_pw_utf8 != nullptr && pw_cap > 0u) out_pw_utf8[0] = '\0';
    if (out_prefer_sasl != nullptr) *out_prefer_sasl = false;
    if (out_user_utf8 == nullptr || user_cap == 0u || out_pw_utf8 == nullptr || pw_cap == 0u) {
        return false;
    }

    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);
    static bool cls_reg = false;
    static const wchar_t k_cls[] = L"RubraSpicePwModal";
    if (!cls_reg) {
        WNDCLASSW wc = {
            .lpfnWndProc = rs_pw_modal_proc,
            .hInstance = hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
        };
        if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
        cls_reg = true;
    }

    rs_pw_modal_t st = { 0 };
    static const DWORD k_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    static const DWORD k_ex_style = WS_EX_DLGMODALFRAME;
    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int w = 0, h = 0;
    rs_win_adjust_window_size(
        rs_win_scale_px(420, odpi), rs_win_scale_px(236, odpi),
        k_style, k_ex_style, odpi, &w, &h);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        k_ex_style,
        k_cls,
        L"SPICE Authentication",
        k_style,
        x, y, w, h,
        owner,
        nullptr,
        hinst,
        &st);
    if (dlg == nullptr) return false;
    rs_win_apply_window_icon(dlg, hinst);
    st.hwnd = dlg;

    int dpi = rs_win_get_dpi(dlg);
    if (dpi != odpi) {
        rs_win_adjust_window_size(
            rs_win_scale_px(420, dpi), rs_win_scale_px(236, dpi),
            k_style, k_ex_style, dpi, &w, &h);
        if (owner != nullptr && GetWindowRect(owner, &or)) {
            x = or.left + ((or.right - or.left) - w) / 2;
            y = or.top + ((or.bottom - or.top) - h) / 2;
            SetWindowPos(dlg, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(dlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    wchar_t prompt[192];
    _snwprintf(prompt, 192u, L"Credentials for %ls:", host_label ? host_label : L"host");
    prompt[191] = L'\0';

    st.lbl = CreateWindowExW(
        0, L"STATIC", prompt, WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.user_lbl = CreateWindowExW(
        0, L"STATIC", L"Username (optional; blank = SPICE ticket or Kerberos SSO):",
        WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.user_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(UINT_PTR)IDC_AUTH_USER_EDIT, hinst, nullptr);
    st.pw_lbl = CreateWindowExW(
        0, L"STATIC", L"Password (optional for Kerberos SSO):",
        WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(UINT_PTR)IDC_AUTH_PW_EDIT, hinst, nullptr);
    st.sasl_chk = CreateWindowExW(
        0, L"BUTTON", L"Prefer SASL / Kerberos (SSO)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(UINT_PTR)IDC_AUTH_SASL_CHK, hinst, nullptr);
    st.ok_btn = CreateWindowExW(
        0, L"BUTTON", L"Connect",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)IDOK, hinst, nullptr);
    st.cancel_btn = CreateWindowExW(
        0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)IDCANCEL, hinst, nullptr);

    rs_pw_apply_layout(&st, dpi);
    if (st.user_edit != nullptr) {
        SendMessageW(st.user_edit, EM_LIMITTEXT, (WPARAM)127u, 0);
    }
    if (st.edit != nullptr) {
        SendMessageW(st.edit, EM_LIMITTEXT, (WPARAM)255u, 0);
    }
    SetFocus(st.edit);
    rs_win_modal_run(dlg, owner, &st.done);

    if (st.ui_font != nullptr) {
        DeleteObject(st.ui_font);
        st.ui_font = nullptr;
    }
    if (st.hint_font != nullptr) {
        DeleteObject(st.hint_font);
        st.hint_font = nullptr;
    }
    if (st.edit_font != nullptr) {
        DeleteObject(st.edit_font);
        st.edit_font = nullptr;
    }

    bool ok = false;
    if (st.accepted) {
        bool uok = rs_wide_to_utf8(st.user_buf, out_user_utf8, user_cap);
        bool pok = rs_wide_to_utf8(st.pw_buf, out_pw_utf8, pw_cap);
        ok = uok && pok;
        if (!ok) {
            out_user_utf8[0] = '\0';
            out_pw_utf8[0] = '\0';
            MessageBoxW(
                owner,
                L"Entered username or password exceeds the maximum supported UTF-8 length.",
                L"Credentials Too Long",
                MB_OK | MB_ICONERROR);
        } else if (out_prefer_sasl != nullptr) {
            *out_prefer_sasl = st.prefer_sasl;
        }
    }
    SecureZeroMemory(st.user_buf, sizeof(st.user_buf));
    SecureZeroMemory(st.pw_buf, sizeof(st.pw_buf));
    return ok;
}

#endif /* _WIN32 */
