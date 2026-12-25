/* SPDX-License-Identifier: MIT */
/* Password dialogs: the SPICE Authentication dialog asked at Connect (with a Tunnel password
 * field when the profile's WireGuard settings are password-sealed, D14), and the dialog that
 * sets that password at import, and the one that changes it. One small layout serves all: a note, edit fields, an
 * optional check box, two buttons. Typed text is wiped from the controls and the buffers. */
#ifdef _WIN32

#include "win_ui_internal.h"

#include "rs_wg_seal.h"

#include <stdio.h>
#include <wchar.h>

enum {
    RS_PW_MAX_FIELDS = 3,
    RS_PW_BUF = RS_WG_PW_MAX + 1,       /* UTF-16 units; UTF-8 bytes are checked separately */
    RS_PW_ID_FIELD0 = 100,
    RS_PW_ID_CHK = 110,
    /* layout, DIPs */
    RS_PW_W = 420, RS_PW_X = 18, RS_PW_IN_W = 384, RS_PW_TOP = 14, RS_PW_NOTE_LINE = 18,
    RS_PW_LBL_H = 20, RS_PW_EDIT_H = 28, RS_PW_FIELD_H = 58, RS_PW_CHK_H = 24, RS_PW_BTN_W = 96,
    RS_PW_BTN_H = 32, RS_PW_BOTTOM = 14,
};

typedef struct {
    const wchar_t *label;
    bool secret;
    int limit;                          /* UTF-16 units the edit takes */
    HWND lbl, edit;
    wchar_t buf[RS_PW_BUF];
} rs_pw_field_t;

typedef struct rs_pw_modal {
    HWND hwnd, note, chk, ok_btn, cancel_btn;
    const wchar_t *title, *note_text, *chk_label, *ok_label;
    int note_lines;
    bool chk_val;
    rs_pw_field_t f[RS_PW_MAX_FIELDS];
    int nf;
    /* On OK: nullptr accepts; otherwise the text to show, and the field to focus in *focus. */
    const wchar_t *(*check)(const struct rs_pw_modal *m, int *focus);
    void *user;                         /* for `check` */
    HFONT ui_font, hint_font, edit_font;
    bool accepted, done;
} rs_pw_modal_t;

static int rs_pw_height_dip(const rs_pw_modal_t *m) {
    int y = RS_PW_TOP;
    if (m->note_text != nullptr) y += m->note_lines * RS_PW_NOTE_LINE + 8;
    y += m->nf * RS_PW_FIELD_H;
    if (m->chk_label != nullptr) y += RS_PW_CHK_H + 8;
    return y + 4 + RS_PW_BTN_H + RS_PW_BOTTOM;
}

static void rs_pw_place(HWND h, int x, int y, int w, int hh, int dpi, HFONT f) {
    if (h == nullptr) return;
    MoveWindow(h, rs_win_scale_px(x, dpi), rs_win_scale_px(y, dpi), rs_win_scale_px(w, dpi), rs_win_scale_px(hh, dpi), TRUE);
    SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
}

static void rs_pw_apply_layout(rs_pw_modal_t *m, int dpi) {
    HFONT new_ui = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT new_hint = rs_win_create_ui_font_pt(dpi, 9, false);
    HFONT new_edit = rs_win_create_ui_font_pt(dpi, 11, false);
    HFONT f_ui = (new_ui != nullptr) ? new_ui : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT f_hint = (new_hint != nullptr) ? new_hint : f_ui;
    HFONT f_edit = (new_edit != nullptr) ? new_edit : f_ui;

    int y = RS_PW_TOP;
    if (m->note != nullptr) {
        rs_pw_place(m->note, RS_PW_X, y, RS_PW_IN_W, m->note_lines * RS_PW_NOTE_LINE, dpi, f_hint);
        y += m->note_lines * RS_PW_NOTE_LINE + 8;
    }
    for (int i = 0; i < m->nf; ++i) {
        rs_pw_place(m->f[i].lbl, RS_PW_X, y, RS_PW_IN_W, RS_PW_LBL_H, dpi, f_hint);
        rs_pw_place(m->f[i].edit, RS_PW_X, y + RS_PW_LBL_H + 2, RS_PW_IN_W, RS_PW_EDIT_H, dpi, f_edit);
        y += RS_PW_FIELD_H;
    }
    if (m->chk != nullptr) {
        rs_pw_place(m->chk, RS_PW_X, y, 300, RS_PW_CHK_H, dpi, f_ui);
        y += RS_PW_CHK_H + 8;
    }
    y += 4;
    rs_pw_place(m->ok_btn, RS_PW_X + RS_PW_IN_W - 2 * RS_PW_BTN_W - 10, y, RS_PW_BTN_W, RS_PW_BTN_H, dpi, f_ui);
    rs_pw_place(m->cancel_btn, RS_PW_X + RS_PW_IN_W - RS_PW_BTN_W, y, RS_PW_BTN_W, RS_PW_BTN_H, dpi, f_ui);

    if (m->ui_font != nullptr) DeleteObject(m->ui_font);
    if (m->hint_font != nullptr) DeleteObject(m->hint_font);
    if (m->edit_font != nullptr) DeleteObject(m->edit_font);
    m->ui_font = new_ui;
    m->hint_font = new_hint;
    m->edit_font = new_edit;
}

static void rs_pw_wipe_fields(rs_pw_modal_t *m) {
    for (int i = 0; i < m->nf; ++i) SecureZeroMemory(m->f[i].buf, sizeof(m->f[i].buf));
}

static LRESULT CALLBACK rs_pw_modal_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_pw_modal_t *m = (rs_pw_modal_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }
    case WM_COMMAND: {
        int cid = LOWORD(wp);
        if (cid == IDOK && m != nullptr) {
            for (int i = 0; i < m->nf; ++i) GetWindowTextW(m->f[i].edit, m->f[i].buf, RS_PW_BUF);
            if (m->chk != nullptr) m->chk_val = (SendMessageW(m->chk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            int focus = 0;
            const wchar_t *why = (m->check != nullptr) ? m->check(m, &focus) : nullptr;
            if (why != nullptr) {
                rs_pw_wipe_fields(m);
                MessageBoxW(hwnd, why, m->title, MB_OK | MB_ICONWARNING);
                if (focus >= 0 && focus < m->nf) {
                    SetFocus(m->f[focus].edit);
                    SendMessageW(m->f[focus].edit, EM_SETSEL, 0, -1);
                }
                return 0;
            }
            for (int i = 0; i < m->nf; ++i) SetWindowTextW(m->f[i].edit, L"");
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
            const RECT *r = (const RECT *)lp;
            if (r != nullptr) {
                SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            rs_pw_apply_layout(m, HIWORD(wp));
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
            for (int i = 0; i < m->nf; ++i) {
                if (m->f[i].edit != nullptr && IsWindow(m->f[i].edit)) SetWindowTextW(m->f[i].edit, L"");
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

/* Shows `m` over `owner` until OK or Cancel; focus starts in field `focus`. */
static bool rs_pw_run(HINSTANCE hinst, HWND owner, rs_pw_modal_t *m, int focus) {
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
        if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        cls_reg = true;
    }

    static const DWORD k_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    static const DWORD k_ex_style = WS_EX_DLGMODALFRAME;
    const int h_dip = rs_pw_height_dip(m);
    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int w = 0, h = 0;
    rs_win_adjust_window_size(rs_win_scale_px(RS_PW_W, odpi), rs_win_scale_px(h_dip, odpi), k_style, k_ex_style, odpi, &w, &h);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }
    HWND dlg = CreateWindowExW(k_ex_style, k_cls, m->title, k_style, x, y, w, h, owner, nullptr, hinst, m);
    if (dlg == nullptr) return false;
    rs_win_apply_window_icon(dlg, hinst);
    m->hwnd = dlg;

    int dpi = rs_win_get_dpi(dlg);
    if (dpi != odpi) {
        rs_win_adjust_window_size(rs_win_scale_px(RS_PW_W, dpi), rs_win_scale_px(h_dip, dpi), k_style, k_ex_style, dpi, &w, &h);
        if (owner != nullptr && GetWindowRect(owner, &or)) {
            SetWindowPos(dlg, nullptr, or.left + ((or.right - or.left) - w) / 2, or.top + ((or.bottom - or.top) - h) / 2,
                         w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(dlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    if (m->note_text != nullptr) {
        m->note = CreateWindowExW(0, L"STATIC", m->note_text, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    }
    for (int i = 0; i < m->nf; ++i) {
        rs_pw_field_t *f = &m->f[i];
        f->lbl = CreateWindowExW(0, L"STATIC", f->label, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
        f->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (f->secret ? ES_PASSWORD : 0),
                                  0, 0, 0, 0, dlg, (HMENU)(UINT_PTR)(RS_PW_ID_FIELD0 + i), hinst, nullptr);
        if (f->edit != nullptr) SendMessageW(f->edit, EM_LIMITTEXT, (WPARAM)f->limit, 0);
    }
    if (m->chk_label != nullptr) {
        m->chk = CreateWindowExW(0, L"BUTTON", m->chk_label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 0, 0, 0, 0, dlg, (HMENU)(UINT_PTR)RS_PW_ID_CHK, hinst, nullptr);
    }
    m->ok_btn = CreateWindowExW(0, L"BUTTON", m->ok_label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                0, 0, 0, 0, dlg, (HMENU)IDOK, hinst, nullptr);
    m->cancel_btn = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    0, 0, 0, 0, dlg, (HMENU)IDCANCEL, hinst, nullptr);
    rs_pw_apply_layout(m, dpi);
    (void)slit_gui_native_attach(dlg, nullptr);   /* light or dark (R3.22) */
    if (focus >= 0 && focus < m->nf) SetFocus(m->f[focus].edit);
    rs_win_modal_run(dlg, owner, &m->done);

    if (m->ui_font != nullptr) DeleteObject(m->ui_font);
    if (m->hint_font != nullptr) DeleteObject(m->hint_font);
    if (m->edit_font != nullptr) DeleteObject(m->edit_font);
    m->ui_font = m->hint_font = m->edit_font = nullptr;
    return m->accepted;
}

static int rs_pw_utf8_len(const wchar_t *s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    return n > 0 ? n - 1 : 0;
}

/* A tunnel password: 1..RS_WG_PW_MAX bytes of UTF-8 (D14). */
static const wchar_t *rs_pw_tunnel_problem(const wchar_t *s) {
    if (s[0] == L'\0') return L"Enter the tunnel password.";
    if (rs_pw_utf8_len(s) > RS_WG_PW_MAX) return L"The tunnel password is longer than 256 bytes (UTF-8).";
    return nullptr;
}

static const wchar_t *rs_pw_check_auth(const rs_pw_modal_t *m, int *focus) {
    *focus = 0;
    return (m->nf == 3) ? rs_pw_tunnel_problem(m->f[0].buf) : nullptr;
}

bool rs_prompt_password_modal(
    HINSTANCE hinst,
    HWND owner,
    const wchar_t *host_label,
    char *out_tunnel_pw_utf8,
    size_t tunnel_pw_cap,
    char *out_user_utf8,
    size_t user_cap,
    char *out_pw_utf8,
    size_t pw_cap,
    bool *out_prefer_sasl) {
    if (out_tunnel_pw_utf8 != nullptr && tunnel_pw_cap > 0u) out_tunnel_pw_utf8[0] = '\0';
    if (out_user_utf8 != nullptr && user_cap > 0u) out_user_utf8[0] = '\0';
    if (out_pw_utf8 != nullptr && pw_cap > 0u) out_pw_utf8[0] = '\0';
    if (out_prefer_sasl != nullptr) *out_prefer_sasl = false;
    if (out_user_utf8 == nullptr || user_cap == 0u || out_pw_utf8 == nullptr || pw_cap == 0u) return false;
    const bool tunnel = (out_tunnel_pw_utf8 != nullptr && tunnel_pw_cap > 0u);

    wchar_t note[192];
    _snwprintf(note, 192u, L"Credentials for %ls:", host_label ? host_label : L"host");
    note[191] = L'\0';
    rs_pw_modal_t m = {
        .title = L"SPICE Authentication",
        .note_text = note,
        .note_lines = 1,
        .chk_label = L"Prefer SASL / Kerberos (SSO)",
        .ok_label = L"Connect",
        .check = rs_pw_check_auth,
    };
    if (tunnel) {
        m.f[m.nf++] = (rs_pw_field_t){ .label = L"Tunnel password (WireGuard settings; asked every time, never saved):",
                                       .secret = true, .limit = RS_PW_BUF - 1 };
    }
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"Username (optional; blank = SPICE ticket or Kerberos SSO):", .limit = 127 };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"Password (optional for Kerberos SSO):", .secret = true, .limit = 255 };
    const int i_user = tunnel ? 1 : 0;

    bool ok = false;
    if (rs_pw_run(hinst, owner, &m, tunnel ? 0 : i_user + 1)) {
        ok = rs_wide_to_utf8(m.f[i_user].buf, out_user_utf8, user_cap) &&
             rs_wide_to_utf8(m.f[i_user + 1].buf, out_pw_utf8, pw_cap) &&
             (!tunnel || rs_wide_to_utf8(m.f[0].buf, out_tunnel_pw_utf8, tunnel_pw_cap));
        if (!ok) {
            SecureZeroMemory(out_user_utf8, user_cap);
            SecureZeroMemory(out_pw_utf8, pw_cap);
            if (tunnel) SecureZeroMemory(out_tunnel_pw_utf8, tunnel_pw_cap);
            MessageBoxW(owner, L"Entered username or password exceeds the maximum supported UTF-8 length.",
                        L"Credentials Too Long", MB_OK | MB_ICONERROR);
        } else if (out_prefer_sasl != nullptr) {
            *out_prefer_sasl = m.chk_val;
        }
    }
    rs_pw_wipe_fields(&m);
    return ok;
}

static const wchar_t *rs_pw_check_new(const rs_pw_modal_t *m, int *focus) {
    *focus = 0;
    const wchar_t *why = rs_pw_tunnel_problem(m->f[0].buf);
    if (why != nullptr) return why;
    if (wcscmp(m->f[0].buf, m->f[1].buf) != 0) return L"The two passwords differ. Type the same password twice.";
    return nullptr;
}

bool rs_prompt_new_tunnel_password(HINSTANCE hinst, HWND owner, char *out_pw_utf8, size_t pw_cap) {
    if (out_pw_utf8 == nullptr || pw_cap == 0u) return false;
    out_pw_utf8[0] = '\0';
    rs_pw_modal_t m = {
        .title = L"Protect the WireGuard Settings",
        .note_text = L"The settings are stored encrypted with this password, so rubraspice.ini works on "
                     L"another PC. It is asked at every connect and never saved. Anyone who has the file "
                     L"can try passwords offline: use a long one.",
        .note_lines = 4,
        .ok_label = L"Encrypt",
        .check = rs_pw_check_new,
    };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"Password:", .secret = true, .limit = RS_PW_BUF - 1 };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"Password again:", .secret = true, .limit = RS_PW_BUF - 1 };
    bool ok = rs_pw_run(hinst, owner, &m, 0) && rs_wide_to_utf8(m.f[0].buf, out_pw_utf8, pw_cap);
    if (!ok) SecureZeroMemory(out_pw_utf8, pw_cap);
    rs_pw_wipe_fields(&m);
    return ok;
}

typedef struct {
    proven_allocator_t alloc;
    const char *sealed;
    char *out;
    size_t cap;
} rs_pw_change_t;

/* Checks the three fields, then re-seals right here, so a wrong current password keeps the
 * dialog open. Argon2id runs twice (open, seal): a wait cursor meanwhile. */
static const wchar_t *rs_pw_check_change(const rs_pw_modal_t *m, int *focus) {
    rs_pw_change_t *c = (rs_pw_change_t *)m->user;
    *focus = 0;
    if (m->f[0].buf[0] == L'\0') return L"Enter the current tunnel password.";
    *focus = 1;
    const wchar_t *why = rs_pw_tunnel_problem(m->f[1].buf);
    if (why != nullptr) return why;
    if (wcscmp(m->f[1].buf, m->f[2].buf) != 0) return L"The two new passwords differ. Type the same password twice.";
    char oldp[RS_WG_PW_MAX * 3 + 1], newp[RS_WG_PW_MAX + 1];
    proven_err_t e = PROVEN_ERR_LIMIT;
    if (rs_wide_to_utf8(m->f[0].buf, oldp, sizeof oldp) && rs_wide_to_utf8(m->f[1].buf, newp, sizeof newp)) {
        HCURSOR old_cur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        e = rs_wg_reseal_pw(c->alloc, c->sealed, (proven_mem_view_t){ .ptr = (const proven_byte_t *)oldp, .size = strlen(oldp) },
                            (proven_mem_view_t){ .ptr = (const proven_byte_t *)newp, .size = strlen(newp) }, c->out, c->cap);
        SetCursor(old_cur);
    }
    SecureZeroMemory(oldp, sizeof oldp);
    SecureZeroMemory(newp, sizeof newp);
    if (proven_is_ok(e)) return nullptr;
    *focus = 0;
    return e == PROVEN_ERR_UNTRUSTED ? L"The current password is wrong (nothing was changed)."
         : e == PROVEN_ERR_LIMIT ? L"The current password is too long."
         : e == PROVEN_ERR_NOMEM ? L"Not enough memory to encrypt the WireGuard settings."
         : e == PROVEN_ERR_IO ? L"No random numbers from Windows: nothing was changed."
         : L"The WireGuard settings could not be encrypted again: nothing was changed.";
}

bool rs_prompt_change_tunnel_password(HINSTANCE hinst, HWND owner, proven_allocator_t alloc, const char *sealed,
                                      char *out_sealed, size_t cap) {
    if (out_sealed == nullptr || cap == 0u || sealed == nullptr) return false;
    out_sealed[0] = '\0';
    rs_pw_change_t c = { .alloc = alloc, .sealed = sealed, .out = out_sealed, .cap = cap };
    rs_pw_modal_t m = {
        .title = L"Change the Tunnel Password",
        .note_text = L"The WireGuard settings are encrypted again with the new password. "
                     L"Save Profile afterwards to keep it; copies of rubraspice.ini elsewhere keep the old one.",
        .note_lines = 3,
        .ok_label = L"Change",
        .check = rs_pw_check_change,
        .user = &c,
    };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"Current password:", .secret = true, .limit = RS_PW_BUF - 1 };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"New password:", .secret = true, .limit = RS_PW_BUF - 1 };
    m.f[m.nf++] = (rs_pw_field_t){ .label = L"New password again:", .secret = true, .limit = RS_PW_BUF - 1 };
    bool ok = rs_pw_run(hinst, owner, &m, 0) && out_sealed[0] != '\0';
    if (!ok) SecureZeroMemory(out_sealed, cap);
    rs_pw_wipe_fields(&m);
    return ok;
}

#endif /* _WIN32 */
