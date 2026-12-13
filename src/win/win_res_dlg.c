/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_res_dlg.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    RS_RES_IDI_APP       = 1,
    ID_RES_CMB_SCALE     = 7001,
    ID_RES_CHK_FORCE     = 7002,
    ID_RES_CMB_PRESET    = 7003,
    ID_RES_EDT_W         = 7004,
    ID_RES_EDT_H         = 7005,
    ID_RES_CHK_FULL      = 7006,
    ID_RES_BTN_CAD       = 7010,
    ID_RES_BTN_INFO      = 7011,
    ID_RES_BTN_MESSAGES  = 7012,
    ID_RES_BTN_SETTINGS  = 7013,
};

typedef struct {
    HWND                hwnd;
    rs_res_dlg_state_t *state;
    bool                accepted;
    bool                done;

    HWND cmb_scale;
    HWND chk_force;
    HWND cmb_preset;
    HWND edt_w;
    HWND edt_h;
    HWND chk_full;
} rs_res_dlg_ui_t;

static const wchar_t *const k_res_scale_labels[] = {
    L"Fit (Keep Aspect)",
    L"1:1 Pixel (Scroll)",
    L"Stretch to Window",
    L"Integer (1x/2x/3x)",
    L"Auto-Resize Guest",
};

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
    unsigned long pw = wcstoul(wb, nullptr, 10);
    unsigned long ph = wcstoul(hb, nullptr, 10);
    if (pw > 0ul) st->forced_width = (uint32_t)pw;
    if (ph > 0ul) st->forced_height = (uint32_t)ph;
    if (st->forced_width < RS_FORCED_W_MIN) st->forced_width = RS_FORCED_W_MIN;
    if (st->forced_width > RS_FORCED_W_MAX) st->forced_width = RS_FORCED_W_MAX;
    if (st->forced_height < RS_FORCED_H_MIN) st->forced_height = RS_FORCED_H_MIN;
    if (st->forced_height > RS_FORCED_H_MAX) st->forced_height = RS_FORCED_H_MAX;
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
        break;

    case WM_CLOSE:
        if (ui != nullptr) {
            ui->accepted = false;
            ui->done = true;
        }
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
    int w = 440, h = 295;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, k_cls, L"RubraSpice \u2014 Display & Resolution",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, owner, nullptr, hinst, &ui);
    if (dlg == nullptr) return false;
    ui.hwnd = dlg;

    HICON big = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(RS_RES_IDI_APP), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED);
    HICON sm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(RS_RES_IDI_APP), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED);
    if (big != nullptr) SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (sm != nullptr) SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)sm);

    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    wchar_t cur_lbl[128];
    _snwprintf(cur_lbl, 128u, L"Guest display: %ux%u   |   Client viewport: %dx%d",
               (unsigned)inout_state->guest_w, (unsigned)inout_state->guest_h,
               inout_state->client_w, inout_state->client_h);
    cur_lbl[127] = L'\0';

    int ycur = 14;
    HWND lcur = CreateWindowExW(0, L"STATIC", cur_lbl, WS_CHILD | WS_VISIBLE,
        16, ycur, 396, 20, dlg, nullptr, hinst, nullptr);
    ycur += 28;

    HWND lsc = CreateWindowExW(0, L"STATIC", L"Scaling mode:", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 130, 20, dlg, nullptr, hinst, nullptr);
    ui.cmb_scale = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        150, ycur, 262, 160, dlg, (HMENU)(INT_PTR)ID_RES_CMB_SCALE, hinst, nullptr);
    for (size_t i = 0u; i < RS_SCALE_MODE_COUNT; ++i) {
        SendMessageW(ui.cmb_scale, CB_ADDSTRING, 0, (LPARAM)k_res_scale_labels[i]);
    }
    SendMessageW(ui.cmb_scale, CB_SETCURSEL, (WPARAM)inout_state->scale_mode, 0);
    ycur += 32;

    ui.chk_force = CreateWindowExW(0, L"BUTTON", L"Force guest resolution (vdagent):",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 240, 22, dlg, (HMENU)(INT_PTR)ID_RES_CHK_FORCE, hinst, nullptr);
    SendMessageW(ui.chk_force, BM_SETCHECK, inout_state->force_resolution ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 28;

    ui.cmb_preset = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        36, ycur, 148, 160, dlg, (HMENU)(INT_PTR)ID_RES_CMB_PRESET, hinst, nullptr);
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
        196, ycur, 88, 22, dlg, (HMENU)(INT_PTR)ID_RES_EDT_W, hinst, nullptr);
    HWND lx = CreateWindowExW(0, L"STATIC", L"x", WS_CHILD | WS_VISIBLE | SS_CENTER,
        288, ycur + 3, 18, 20, dlg, nullptr, hinst, nullptr);
    ui.edt_h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", hb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        310, ycur, 88, 22, dlg, (HMENU)(INT_PTR)ID_RES_EDT_H, hinst, nullptr);
    rs_res_sync_force_enabled(&ui);
    ycur += 32;

    ui.chk_full = CreateWindowExW(0, L"BUTTON", L"Fullscreen (Ctrl+Alt+Enter)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 260, 22, dlg, (HMENU)(INT_PTR)ID_RES_CHK_FULL, hinst, nullptr);
    SendMessageW(ui.chk_full, BM_SETCHECK, inout_state->fullscreen ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 32;

    HWND bcad = CreateWindowExW(0, L"BUTTON", L"Ctrl+Alt+Del",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        16, ycur, 96, 26, dlg, (HMENU)(INT_PTR)ID_RES_BTN_CAD, hinst, nullptr);
    HWND binf = CreateWindowExW(0, L"BUTTON", L"Session Info",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        118, ycur, 96, 26, dlg, (HMENU)(INT_PTR)ID_RES_BTN_INFO, hinst, nullptr);
    HWND bmsg = CreateWindowExW(0, L"BUTTON", L"Messages",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        220, ycur, 92, 26, dlg, (HMENU)(INT_PTR)ID_RES_BTN_MESSAGES, hinst, nullptr);
    HWND bset = CreateWindowExW(0, L"BUTTON", L"Settings",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        318, ycur, 94, 26, dlg, (HMENU)(INT_PTR)ID_RES_BTN_SETTINGS, hinst, nullptr);
    ycur += 40;

    HWND okb = CreateWindowExW(0, L"BUTTON", L"Apply",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        232, ycur, 86, 28, dlg, (HMENU)(INT_PTR)IDOK, hinst, nullptr);
    HWND cnb = CreateWindowExW(0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        326, ycur, 86, 28, dlg, (HMENU)(INT_PTR)IDCANCEL, hinst, nullptr);

    HWND ctrls[] = {
        lcur, lsc, ui.cmb_scale, ui.chk_force, ui.cmb_preset, ui.edt_w, lx, ui.edt_h,
        ui.chk_full, bcad, binf, bmsg, bset, okb, cnb,
    };
    for (size_t i = 0u; i < sizeof(ctrls) / sizeof(ctrls[0]); ++i) {
        if (ctrls[i] != nullptr) SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)font, FALSE);
    }

    if (owner != nullptr) EnableWindow(owner, FALSE);
    SetFocus(ui.cmb_scale);

    MSG msg;
    while (!ui.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (owner != nullptr) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    DestroyWindow(dlg);
    return ui.accepted;
}

#endif /* _WIN32 */
