/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_res_dlg.h"
#include "win_modal.h"
#include "win_resources.h"
#include "slit_gui.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    ID_RES_CMB_SCALE     = 7001,
    ID_RES_CHK_FORCE     = 7002,
    ID_RES_CMB_PRESET    = 7003,
    ID_RES_EDT_W         = 7004,
    ID_RES_EDT_H         = 7005,
    ID_RES_CHK_FULL      = 7006,
    ID_RES_CMB_HIDPI     = 7007,
    ID_RES_CMB_MONITORS  = 7008,
    ID_RES_CMB_MONWIN    = 7009,
    ID_RES_CMB_SHOWMON   = 7016,
    ID_RES_BTN_CAD       = 7010,
    ID_RES_BTN_INFO      = 7011,
    ID_RES_BTN_MESSAGES  = 7012,
    ID_RES_BTN_SETTINGS  = 7013,
    ID_RES_BTN_USB       = 7014,
    ID_RES_BTN_RECEIVED  = 7015,
};

typedef struct {
    HWND                hwnd;
    rs_res_dlg_state_t *state;
    HFONT               font;
    bool                accepted;
    bool                done;

    HWND lbl_cur;
    HWND lbl_scale;
    HWND cmb_scale;
    HWND lbl_hidpi;
    HWND cmb_hidpi;
    HWND lbl_mon;
    HWND cmb_mon;
    HWND lbl_monwin;
    HWND cmb_monwin;
    HWND lbl_show;
    HWND cmb_show;
    HWND chk_force;
    HWND cmb_preset;
    HWND edt_w;
    HWND lbl_x;
    HWND edt_h;
    HWND chk_full;
    HWND btn_cad;
    HWND btn_info;
    HWND btn_msg;
    HWND btn_set;
    HWND btn_usb;
    HWND btn_recv;
    HWND btn_ok;
    HWND btn_cancel;
} rs_res_dlg_ui_t;

static const wchar_t *const k_res_scale_labels[] = {
    L"Fit (Keep Aspect)",
    L"1:1 Pixel (Scroll)",
    L"Stretch to Window",
    L"Integer (1x/2x/3x)",
    L"Auto-Resize Guest",
};

static const wchar_t *const k_res_hidpi_labels[] = {
    L"Logical DIPs (Sync Host DPI)",
    L"Guest native pixels (Guest handles HiDPI)",
    L"Client UI only (Unscaled, ignore DPI move)",
};

_Static_assert(sizeof(k_res_scale_labels) / sizeof(k_res_scale_labels[0]) == RS_SCALE_MODE_COUNT,
               "k_res_scale_labels must match RS_SCALE_MODE_COUNT");
_Static_assert(sizeof(k_res_hidpi_labels) / sizeof(k_res_hidpi_labels[0]) == RS_HIDPI_SYNC_COUNT,
               "k_res_hidpi_labels must match RS_HIDPI_SYNC_COUNT");

static const struct {
    const wchar_t *label;
    uint32_t       w;
    uint32_t       h;
} k_res_presets[] = {
    { L"Custom",    0u,    0u },
    { L"1280x720",  1280u, 720u },
    { L"1366x768",  1366u, 768u },
    { L"1600x900",  1600u, 900u },
    { L"1920x1080", 1920u, 1080u },
    { L"2560x1440", 2560u, 1440u },
    { L"2560x1600", 2560u, 1600u },
};

static void rs_res_sync_force_enabled(rs_res_dlg_ui_t *ui) {
    BOOL en = (SendMessageW(ui->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED) ? TRUE : FALSE;
    EnableWindow(ui->cmb_preset, en);
    EnableWindow(ui->edt_w, en);
    EnableWindow(ui->edt_h, en);
}

/* "Show" picks a monitor only in one-window mode with more than one monitor. */
static void rs_res_sync_monwin_enabled(rs_res_dlg_ui_t *ui) {
    bool one = SendMessageW(ui->cmb_monwin, CB_GETCURSEL, 0, 0) == 1;
    LRESULT n = SendMessageW(ui->cmb_show, CB_GETCOUNT, 0, 0);
    EnableWindow(ui->cmb_show, (one && n > 1) ? TRUE : FALSE);
}

static void rs_res_read_fields(rs_res_dlg_ui_t *ui) {
    rs_res_dlg_state_t *st = ui->state;
    LRESULT si = SendMessageW(ui->cmb_scale, CB_GETCURSEL, 0, 0);
    if (si >= 0 && si < RS_SCALE_MODE_COUNT) {
        st->scale_mode = (rs_scale_mode_t)si;
    }
    st->force_resolution = (SendMessageW(ui->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->fullscreen = (SendMessageW(ui->chk_full, BM_GETCHECK, 0, 0) == BST_CHECKED);

    wchar_t wb[16] = { 0 }, hb[16] = { 0 };
    GetWindowTextW(ui->edt_w, wb, 16);
    GetWindowTextW(ui->edt_h, hb, 16);
    uint32_t pw = 0u, ph = 0u;
    if (rs_win_parse_u32_strict(wb, 1u, 65535u, &pw)) st->forced_width = pw;
    if (rs_win_parse_u32_strict(hb, 1u, 65535u, &ph)) st->forced_height = ph;
    if (st->forced_width < RS_FORCED_W_MIN) st->forced_width = RS_FORCED_W_MIN;
    if (st->forced_width > RS_FORCED_W_MAX) st->forced_width = RS_FORCED_W_MAX;
    if (st->forced_height < RS_FORCED_H_MIN) st->forced_height = RS_FORCED_H_MIN;
    if (st->forced_height > RS_FORCED_H_MAX) st->forced_height = RS_FORCED_H_MAX;
    LRESULT hi = SendMessageW(ui->cmb_hidpi, CB_GETCURSEL, 0, 0);
    if (hi >= 0 && hi < RS_HIDPI_SYNC_COUNT) {
        st->hidpi_sync = (rs_hidpi_sync_t)hi;
    }
    if (ui->cmb_mon != nullptr) {
        LRESULT mi = SendMessageW(ui->cmb_mon, CB_GETCURSEL, 0, 0);
        if (mi >= 0) {
            st->desired_monitors = (uint32_t)mi + 1u;
        }
    }
    st->one_window = SendMessageW(ui->cmb_monwin, CB_GETCURSEL, 0, 0) == 1;
    LRESULT vi = SendMessageW(ui->cmb_show, CB_GETCURSEL, 0, 0);
    st->view_mon = (vi > 0) ? (uint32_t)vi : 0u;
}

static void rs_res_apply_layout(rs_res_dlg_ui_t *ui, int dpi) {
    if (ui == nullptr) return;
    HFONT new_font = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT f = (new_font != nullptr) ? new_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    const struct { HWND h; int x; int y; int w; int hgt; } items[] = {
        { ui->lbl_cur,    16,  14, 428,  22 },
        { ui->lbl_scale,  16,  46, 130,  22 },
        { ui->cmb_scale, 150,  42, 294, 180 },
        { ui->lbl_hidpi,  16,  80, 130,  22 },
        { ui->cmb_hidpi, 150,  76, 294, 150 },
        { ui->lbl_mon,    16, 114, 130,  22 },
        { ui->cmb_mon,   150, 110, 294, 150 },
        { ui->lbl_monwin, 16, 148, 130,  22 },
        { ui->cmb_monwin,150, 144, 294, 120 },
        { ui->lbl_show,   16, 182, 130,  22 },
        { ui->cmb_show,  150, 178, 294, 150 },
        { ui->chk_force,  16, 216, 280,  24 },
        { ui->cmb_preset, 36, 246, 160, 180 },
        { ui->edt_w,     208, 246,  92,  26 },
        { ui->lbl_x,     304, 249,  18,  22 },
        { ui->edt_h,     326, 246,  92,  26 },
        { ui->chk_full,   16, 284, 280,  24 },
        { ui->btn_cad,    16, 320,  80,  30 },
        { ui->btn_info,  103, 320,  80,  30 },
        { ui->btn_msg,   190, 320,  80,  30 },
        { ui->btn_set,   277, 320,  80,  30 },
        { ui->btn_usb,   364, 320,  80,  30 },
        { ui->btn_recv,   16, 368, 150,  32 },
        { ui->btn_ok,    248, 368,  94,  32 },
        { ui->btn_cancel,350, 368,  94,  32 },
    };
    for (size_t i = 0u; i < sizeof(items) / sizeof(items[0]); ++i) {
        if (items[i].h != nullptr) {
            MoveWindow(items[i].h,
                rs_win_scale_px(items[i].x, dpi),
                rs_win_scale_px(items[i].y, dpi),
                rs_win_scale_px(items[i].w, dpi),
                rs_win_scale_px(items[i].hgt, dpi),
                TRUE);
            SendMessageW(items[i].h, WM_SETFONT, (WPARAM)f, TRUE);
        }
    }
    if (ui->font != nullptr) {
        DeleteObject(ui->font);
    }
    ui->font = new_font;
}

static LRESULT CALLBACK rs_res_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_res_dlg_ui_t *ui = (rs_res_dlg_ui_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        ui = (rs_res_dlg_ui_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ui);
        return 0;
    }
    case WM_COMMAND:
        if (ui == nullptr) break;
        if (LOWORD(wp) == ID_RES_CMB_MONWIN && HIWORD(wp) == CBN_SELCHANGE) {
            rs_res_sync_monwin_enabled(ui);
            return 0;
        }
        if (LOWORD(wp) == ID_RES_CHK_FORCE) {
            rs_res_sync_force_enabled(ui);
            return 0;
        }
        if (LOWORD(wp) == ID_RES_CMB_PRESET && HIWORD(wp) == CBN_SELCHANGE) {
            LRESULT idx = SendMessageW(ui->cmb_preset, CB_GETCURSEL, 0, 0);
            if (idx > 0 && (size_t)idx < sizeof(k_res_presets) / sizeof(k_res_presets[0])) {
                wchar_t wb[16], hb[16];
                _snwprintf(wb, 16u, L"%u", (unsigned)k_res_presets[idx].w);
                _snwprintf(hb, 16u, L"%u", (unsigned)k_res_presets[idx].h);
                SetWindowTextW(ui->edt_w, wb);
                SetWindowTextW(ui->edt_h, hb);
            }
            return 0;
        }
        if (LOWORD(wp) == IDOK) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_APPLY;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            ui->accepted = false;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_CAD) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_CAD;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_INFO) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_INFO;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_MESSAGES) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_MESSAGES;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_SETTINGS) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_SETTINGS;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_USB) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_USB;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        if (LOWORD(wp) == ID_RES_BTN_RECEIVED) {
            rs_res_read_fields(ui);
            ui->state->action = RS_RES_ACT_RECEIVED;
            ui->accepted = true;
            ui->done = true;
            return 0;
        }
        break;

    case WM_DPICHANGED:
        if (ui != nullptr) {
            int new_dpi = HIWORD(wp);
            const RECT *r = (const RECT *)lp;
            if (r != nullptr) {
                SetWindowPos(
                    hwnd, nullptr,
                    r->left, r->top,
                    r->right - r->left, r->bottom - r->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            rs_res_apply_layout(ui, new_dpi);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;

    case WM_CLOSE:
        if (ui != nullptr) {
            ui->accepted = false;
            ui->done = true;
        }
        return 0;

    case WM_DESTROY:
        if (ui != nullptr && !ui->done) {
            ui->accepted = false;
            ui->done = true;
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

bool rs_win_res_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_res_dlg_state_t *inout_state) {
    if (inout_state == nullptr) return false;
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);

    static bool cls_reg = false;
    static const wchar_t k_cls[] = L"RubraSpiceResDlg";
    if (!cls_reg) {
        WNDCLASSW wc = {
            .lpfnWndProc = rs_res_dlg_proc,
            .hInstance = hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
        };
        if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        cls_reg = true;
    }

    rs_res_dlg_ui_t ui = { .state = inout_state };
    static const DWORD k_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    static const DWORD k_ex_style = WS_EX_DLGMODALFRAME;
    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int w = 0, h = 0;
    rs_win_adjust_window_size(
        rs_win_scale_px(460, odpi), rs_win_scale_px(418, odpi),
        k_style, k_ex_style, odpi, &w, &h);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        k_ex_style, k_cls, L"RubraSpice - Display & Resolution",
        k_style,
        x, y, w, h, owner, nullptr, hinst, &ui);
    if (dlg == nullptr) return false;
    ui.hwnd = dlg;

    rs_win_apply_window_icon(dlg, hinst);

    int dpi = rs_win_get_dpi(dlg);
    if (dpi != odpi) {
        rs_win_adjust_window_size(
            rs_win_scale_px(460, dpi), rs_win_scale_px(418, dpi),
            k_style, k_ex_style, dpi, &w, &h);
        if (owner != nullptr && GetWindowRect(owner, &or)) {
            x = or.left + ((or.right - or.left) - w) / 2;
            y = or.top + ((or.bottom - or.top) - h) / 2;
            SetWindowPos(dlg, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(dlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    int hd = (inout_state->host_dpi >= 96) ? inout_state->host_dpi : dpi;
    int pct = (hd * 100 + 48) / 96;
    wchar_t cur_lbl[128];
    _snwprintf(cur_lbl, 128u, L"Guest: %ux%u   |   View: %dx%d   |   Host DPI: %d%% (%d)",
               (unsigned)inout_state->guest_w, (unsigned)inout_state->guest_h,
               inout_state->client_w, inout_state->client_h, pct, hd);
    cur_lbl[127] = L'\0';

    ui.lbl_cur = CreateWindowExW(0, L"STATIC", cur_lbl, WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.lbl_scale = CreateWindowExW(0, L"STATIC", L"Scaling mode:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.cmb_scale = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_SCALE, hinst, nullptr);
    for (size_t i = 0u; i < RS_SCALE_MODE_COUNT; ++i) {
        SendMessageW(ui.cmb_scale, CB_ADDSTRING, 0, (LPARAM)k_res_scale_labels[i]);
    }
    SendMessageW(ui.cmb_scale, CB_SETCURSEL, (WPARAM)inout_state->scale_mode, 0);

    ui.lbl_hidpi = CreateWindowExW(0, L"STATIC", L"HiDPI sync:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.cmb_hidpi = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_HIDPI, hinst, nullptr);
    for (size_t i = 0u; i < RS_HIDPI_SYNC_COUNT; ++i) {
        SendMessageW(ui.cmb_hidpi, CB_ADDSTRING, 0, (LPARAM)k_res_hidpi_labels[i]);
    }
    rs_hidpi_sync_t cur_hs = ((unsigned)inout_state->hidpi_sync < (unsigned)RS_HIDPI_SYNC_COUNT)
        ? inout_state->hidpi_sync : RS_HIDPI_SYNC_LOGICAL;
    SendMessageW(ui.cmb_hidpi, CB_SETCURSEL, (WPARAM)cur_hs, 0);

    uint32_t max_mons = inout_state->max_monitors;
    if (max_mons < 1u) max_mons = 1u;
    if (max_mons > 4u) max_mons = 4u;
    uint32_t act_mons = inout_state->active_monitors;
    if (act_mons < 1u) act_mons = 1u;
    if (act_mons > max_mons) act_mons = max_mons;
    if (inout_state->desired_monitors == 0u) inout_state->desired_monitors = act_mons;

    ui.lbl_mon = CreateWindowExW(0, L"STATIC", L"Monitors:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.cmb_mon = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_MONITORS, hinst, nullptr);
    for (uint32_t mi = 1u; mi <= max_mons; ++mi) {
        wchar_t mlbl[32];
        _snwprintf(mlbl, 32u, mi == 1u ? L"1 Monitor" : L"%u Monitors", (unsigned)mi);
        mlbl[31] = L'\0';
        SendMessageW(ui.cmb_mon, CB_ADDSTRING, 0, (LPARAM)mlbl);
    }
    SendMessageW(ui.cmb_mon, CB_SETCURSEL, (WPARAM)(act_mons - 1u), 0);
    if (max_mons <= 1u) EnableWindow(ui.cmb_mon, FALSE);

    ui.lbl_monwin = CreateWindowExW(0, L"STATIC", L"Monitor windows:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.cmb_monwin = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_MONWIN, hinst, nullptr);
    SendMessageW(ui.cmb_monwin, CB_ADDSTRING, 0, (LPARAM)L"Each monitor in its own window");
    SendMessageW(ui.cmb_monwin, CB_ADDSTRING, 0, (LPARAM)L"One window, switch monitors");
    SendMessageW(ui.cmb_monwin, CB_SETCURSEL, inout_state->one_window ? 1 : 0, 0);
    ui.lbl_show = CreateWindowExW(0, L"STATIC", L"Show monitor:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.cmb_show = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_SHOWMON, hinst, nullptr);
    for (uint32_t mi = 1u; mi <= act_mons; ++mi) {
        wchar_t slbl[32];
        _snwprintf(slbl, 32u, L"Monitor %u", (unsigned)mi);
        slbl[31] = L'\0';
        SendMessageW(ui.cmb_show, CB_ADDSTRING, 0, (LPARAM)slbl);
    }
    uint32_t vm = (inout_state->view_mon < act_mons) ? inout_state->view_mon : 0u;
    SendMessageW(ui.cmb_show, CB_SETCURSEL, (WPARAM)vm, 0);
    rs_res_sync_monwin_enabled(&ui);

    ui.chk_force = CreateWindowExW(0, L"BUTTON", L"Force guest resolution (vdagent):",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CHK_FORCE, hinst, nullptr);
    SendMessageW(ui.chk_force, BM_SETCHECK, inout_state->force_resolution ? BST_CHECKED : BST_UNCHECKED, 0);

    ui.cmb_preset = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CMB_PRESET, hinst, nullptr);
    int sel_p = 0;
    for (size_t i = 0u; i < sizeof(k_res_presets) / sizeof(k_res_presets[0]); ++i) {
        SendMessageW(ui.cmb_preset, CB_ADDSTRING, 0, (LPARAM)k_res_presets[i].label);
        if (k_res_presets[i].w == inout_state->forced_width &&
            k_res_presets[i].h == inout_state->forced_height) {
            sel_p = (int)i;
        }
    }
    SendMessageW(ui.cmb_preset, CB_SETCURSEL, (WPARAM)sel_p, 0);

    wchar_t wb[16], hb[16];
    _snwprintf(wb, 16u, L"%u", (unsigned)inout_state->forced_width);
    _snwprintf(hb, 16u, L"%u", (unsigned)inout_state->forced_height);
    ui.edt_w = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_EDT_W, hinst, nullptr);
    ui.lbl_x = CreateWindowExW(0, L"STATIC", L"x", WS_CHILD | WS_VISIBLE | SS_CENTER,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.edt_h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", hb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_EDT_H, hinst, nullptr);
    if (ui.edt_w != nullptr) SendMessageW(ui.edt_w, EM_LIMITTEXT, (WPARAM)5u, 0);
    if (ui.edt_h != nullptr) SendMessageW(ui.edt_h, EM_LIMITTEXT, (WPARAM)5u, 0);
    rs_res_sync_force_enabled(&ui);

    ui.chk_full = CreateWindowExW(0, L"BUTTON", L"Fullscreen (Ctrl+Alt+Enter)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_CHK_FULL, hinst, nullptr);
    SendMessageW(ui.chk_full, BM_SETCHECK, inout_state->fullscreen ? BST_CHECKED : BST_UNCHECKED, 0);

    ui.btn_cad = CreateWindowExW(0, L"BUTTON", L"Ctrl+Alt+Del",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_CAD, hinst, nullptr);
    ui.btn_info = CreateWindowExW(0, L"BUTTON", L"Session Info",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_INFO, hinst, nullptr);
    ui.btn_msg = CreateWindowExW(0, L"BUTTON", L"Messages",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_MESSAGES, hinst, nullptr);
    ui.btn_set = CreateWindowExW(0, L"BUTTON", L"Settings",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_SETTINGS, hinst, nullptr);
    ui.btn_usb = CreateWindowExW(0, L"BUTTON", L"USB...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_USB, hinst, nullptr);
    ui.btn_recv = CreateWindowExW(0, L"BUTTON", L"Received Files",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_RES_BTN_RECEIVED, hinst, nullptr);

    ui.btn_ok = CreateWindowExW(0, L"BUTTON", L"Apply",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDOK, hinst, nullptr);
    ui.btn_cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDCANCEL, hinst, nullptr);

    rs_res_apply_layout(&ui, dpi);
    (void)slit_gui_native_attach(dlg, nullptr);   /* light or dark (R3.22) */
    SetFocus(ui.cmb_scale);
    rs_win_modal_run(dlg, owner, &ui.done);
    if (ui.font != nullptr) {
        DeleteObject(ui.font);
        ui.font = nullptr;
    }
    return ui.accepted;
}

#endif /* _WIN32 */
