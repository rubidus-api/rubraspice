/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_settings_dlg.h"
#include "win_modal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RS_SET_IDI_APP        = 1,
    ID_SET_CHK_TLS        = 6001,
    ID_SET_CMB_COMP       = 6002,
    ID_SET_CMB_SCALE      = 6003,
    ID_SET_CHK_FORCE_RES  = 6004,
    ID_SET_EDT_FORCE_W    = 6005,
    ID_SET_EDT_FORCE_H    = 6006,
    ID_SET_CHK_PIN_TB     = 6007,
    ID_SET_CHK_AUTO_CAP   = 6008,
    ID_SET_CHK_CAP_CONN   = 6009,
    ID_SET_CMB_CLIP       = 6010,
    ID_SET_CHK_XFER       = 6011,
    ID_SET_EDT_DL_DIR     = 6012,
    ID_SET_CHK_LOG_OPEN   = 6013,
    ID_SET_CHK_LOG_VERB   = 6014,
    ID_SET_CMB_DL_POL     = 6015,
};

typedef struct {
    HWND                 hwnd;
    rs_global_settings_t *settings;
    bool                 accepted;
    bool                 done;

    HWND chk_tls;
    HWND cmb_comp;
    HWND cmb_scale;
    HWND chk_force;
    HWND edt_fw;
    HWND edt_fh;
    HWND chk_pin;
    HWND chk_auto_cap;
    HWND chk_cap_conn;
    HWND cmb_clip;
    HWND chk_xfer;
    HWND cmb_dl_pol;
    HWND edt_dl;
    HWND chk_log_open;
    HWND chk_log_verb;
} rs_settings_dlg_state_t;

static const struct {
    rs_spice_image_compression_t val;
    const wchar_t *label;
} k_comp_items[] = {
    { RS_SPICE_IMAGE_COMPRESSION_LZ,       L"LZ (Recommended)" },
    { RS_SPICE_IMAGE_COMPRESSION_AUTO_LZ,  L"Auto LZ" },
    { RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ, L"Auto GLZ" },
    { RS_SPICE_IMAGE_COMPRESSION_GLZ,      L"GLZ" },
    { RS_SPICE_IMAGE_COMPRESSION_QUIC,     L"QUIC" },
    { RS_SPICE_IMAGE_COMPRESSION_LZ4,      L"LZ4" },
    { RS_SPICE_IMAGE_COMPRESSION_OFF,      L"Off (Uncompressed)" },
};

static const wchar_t *const k_scale_items[] = {
    L"Fit (Keep Aspect)",
    L"1:1 Pixel (Scroll)",
    L"Stretch to Window",
    L"Integer (1x/2x/3x)",
    L"Auto-Resize Guest",
};

static const wchar_t *const k_clip_items[] = {
    L"Bidirectional",
    L"Host -> Guest only",
    L"Guest -> Host only",
    L"Disabled",
};

static const wchar_t *const k_dl_policy_items[] = {
    L"Off (Block guest downloads)",
    L"Ask before saving (Default)",
    L"Auto-save to Downloads folder",
};

_Static_assert(sizeof(k_scale_items) / sizeof(k_scale_items[0]) == RS_SCALE_MODE_COUNT,
               "k_scale_items must match RS_SCALE_MODE_COUNT");
_Static_assert(sizeof(k_clip_items) / sizeof(k_clip_items[0]) == RS_CLIP_MODE_COUNT,
               "k_clip_items must match RS_CLIP_MODE_COUNT");
_Static_assert(sizeof(k_dl_policy_items) / sizeof(k_dl_policy_items[0]) == RS_DL_POLICY_COUNT,
               "k_dl_policy_items must match RS_DL_POLICY_COUNT");

static void rs_sync_force_edits_enabled(rs_settings_dlg_state_t *st) {
    BOOL en = (SendMessageW(st->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED) ? TRUE : FALSE;
    EnableWindow(st->edt_fw, en);
    EnableWindow(st->edt_fh, en);
}

static LRESULT CALLBACK rs_settings_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_settings_dlg_state_t *st = (rs_settings_dlg_state_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        st = (rs_settings_dlg_state_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        return 0;
    }
    case WM_COMMAND:
        if (st == nullptr) break;
        if (LOWORD(wp) == ID_SET_CHK_FORCE_RES) {
            rs_sync_force_edits_enabled(st);
            return 0;
        }
        if (LOWORD(wp) == IDOK) {
            rs_global_settings_t out = *st->settings;
            out.default_tls = (SendMessageW(st->chk_tls, BM_GETCHECK, 0, 0) == BST_CHECKED);

            LRESULT ci = SendMessageW(st->cmb_comp, CB_GETCURSEL, 0, 0);
            if (ci >= 0 && (size_t)ci < sizeof(k_comp_items) / sizeof(k_comp_items[0])) {
                out.preferred_compression = k_comp_items[ci].val;
            }
            LRESULT si = SendMessageW(st->cmb_scale, CB_GETCURSEL, 0, 0);
            if (si >= 0 && si < RS_SCALE_MODE_COUNT) {
                out.scale_mode = (rs_scale_mode_t)si;
            }
            out.force_resolution = (SendMessageW(st->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED);
            wchar_t wb[16] = { 0 }, hb[16] = { 0 };
            GetWindowTextW(st->edt_fw, wb, 16);
            GetWindowTextW(st->edt_fh, hb, 16);
            unsigned long pw = wcstoul(wb, nullptr, 10);
            unsigned long ph = wcstoul(hb, nullptr, 10);
            if (pw > 0ul) out.forced_width = (uint32_t)pw;
            if (ph > 0ul) out.forced_height = (uint32_t)ph;

            out.toolbar_pinned = (SendMessageW(st->chk_pin, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.auto_capture_fullscreen = (SendMessageW(st->chk_auto_cap, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.capture_on_connect = (SendMessageW(st->chk_cap_conn, BM_GETCHECK, 0, 0) == BST_CHECKED);

            LRESULT li = SendMessageW(st->cmb_clip, CB_GETCURSEL, 0, 0);
            if (li >= 0 && li < RS_CLIP_MODE_COUNT) {
                out.clipboard_mode = (rs_clipboard_mode_t)li;
            }
            out.file_xfer_enabled = (SendMessageW(st->chk_xfer, BM_GETCHECK, 0, 0) == BST_CHECKED);
            LRESULT dpi = SendMessageW(st->cmb_dl_pol, CB_GETCURSEL, 0, 0);
            if (dpi >= 0 && dpi < RS_DL_POLICY_COUNT) {
                out.download_policy = (rs_download_policy_t)dpi;
            }
            wchar_t dlw[260] = { 0 };
            GetWindowTextW(st->edt_dl, dlw, 260);
            (void)WideCharToMultiByte(CP_UTF8, 0, dlw, -1, out.download_dir, sizeof(out.download_dir), nullptr, nullptr);
            out.download_dir[sizeof(out.download_dir) - 1u] = '\0';

            out.log_auto_open_on_error = (SendMessageW(st->chk_log_open, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.log_verbose = (SendMessageW(st->chk_log_verb, BM_GETCHECK, 0, 0) == BST_CHECKED);

            rs_settings_normalize(&out);
            *st->settings = out;
            st->accepted = true;
            st->done = true;
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            st->accepted = false;
            st->done = true;
            return 0;
        }
        break;

    case WM_CLOSE:
        if (st != nullptr) {
            st->accepted = false;
            st->done = true;
        }
        return 0;

    case WM_DESTROY:
        if (st != nullptr) {
            st->accepted = false;
            st->done = true;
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

bool rs_win_settings_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_global_settings_t *inout_settings) {
    if (inout_settings == nullptr) return false;
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);

    static bool cls_reg = false;
    static const wchar_t k_cls[] = L"RubraSpiceSettingsDlg";
    if (!cls_reg) {
        WNDCLASSW wc = {
            .lpfnWndProc = rs_settings_dlg_proc,
            .hInstance = hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
        };
        if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        cls_reg = true;
    }

    rs_settings_dlg_state_t st = { .settings = inout_settings };
    int w = 470, h = 506;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, k_cls, L"RubraSpice \u2014 Global Settings",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, owner, nullptr, hinst, &st);
    if (dlg == nullptr) return false;
    st.hwnd = dlg;

    HICON big = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(RS_SET_IDI_APP), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED);
    HICON sm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(RS_SET_IDI_APP), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED);
    if (big != nullptr) SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (sm != nullptr) SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)sm);

    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    int ycur = 14;

    st.chk_tls = CreateWindowExW(0, L"BUTTON", L"Default new profiles to Verified TLS",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_TLS, hinst, nullptr);
    SendMessageW(st.chk_tls, BM_SETCHECK, inout_settings->default_tls ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 30;

    HWND lcomp = CreateWindowExW(0, L"STATIC", L"Preferred image compression:", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 185, 20, dlg, nullptr, hinst, nullptr);
    st.cmb_comp = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        208, ycur, 236, 180, dlg, (HMENU)(INT_PTR)ID_SET_CMB_COMP, hinst, nullptr);
    int sel_comp = 0;
    for (size_t i = 0u; i < sizeof(k_comp_items) / sizeof(k_comp_items[0]); ++i) {
        SendMessageW(st.cmb_comp, CB_ADDSTRING, 0, (LPARAM)k_comp_items[i].label);
        if (k_comp_items[i].val == inout_settings->preferred_compression) sel_comp = (int)i;
    }
    SendMessageW(st.cmb_comp, CB_SETCURSEL, (WPARAM)sel_comp, 0);
    ycur += 32;

    HWND lscale = CreateWindowExW(0, L"STATIC", L"Default display scaling:", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 185, 20, dlg, nullptr, hinst, nullptr);
    st.cmb_scale = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        208, ycur, 236, 160, dlg, (HMENU)(INT_PTR)ID_SET_CMB_SCALE, hinst, nullptr);
    for (size_t i = 0u; i < RS_SCALE_MODE_COUNT; ++i) {
        SendMessageW(st.cmb_scale, CB_ADDSTRING, 0, (LPARAM)k_scale_items[i]);
    }
    SendMessageW(st.cmb_scale, CB_SETCURSEL, (WPARAM)inout_settings->scale_mode, 0);
    ycur += 32;

    st.chk_force = CreateWindowExW(0, L"BUTTON", L"Force guest resolution via vdagent:",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 240, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_FORCE_RES, hinst, nullptr);
    SendMessageW(st.chk_force, BM_SETCHECK, inout_settings->force_resolution ? BST_CHECKED : BST_UNCHECKED, 0);
    wchar_t fwb[16], fhb[16];
    _snwprintf(fwb, 16u, L"%u", (unsigned)inout_settings->forced_width);
    _snwprintf(fhb, 16u, L"%u", (unsigned)inout_settings->forced_height);
    st.edt_fw = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", fwb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        264, ycur, 72, 22, dlg, (HMENU)(INT_PTR)ID_SET_EDT_FORCE_W, hinst, nullptr);
    HWND lx = CreateWindowExW(0, L"STATIC", L"x", WS_CHILD | WS_VISIBLE | SS_CENTER,
        340, ycur + 3, 18, 20, dlg, nullptr, hinst, nullptr);
    st.edt_fh = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", fhb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        362, ycur, 72, 22, dlg, (HMENU)(INT_PTR)ID_SET_EDT_FORCE_H, hinst, nullptr);
    rs_sync_force_edits_enabled(&st);
    ycur += 32;

    st.chk_pin = CreateWindowExW(0, L"BUTTON", L"Pin viewer toolbar by default",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_PIN_TB, hinst, nullptr);
    SendMessageW(st.chk_pin, BM_SETCHECK, inout_settings->toolbar_pinned ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 26;

    st.chk_auto_cap = CreateWindowExW(0, L"BUTTON", L"Auto-enable Input Capture in Fullscreen",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_AUTO_CAP, hinst, nullptr);
    SendMessageW(st.chk_auto_cap, BM_SETCHECK, inout_settings->auto_capture_fullscreen ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 26;

    st.chk_cap_conn = CreateWindowExW(0, L"BUTTON", L"Enable Input Capture automatically on connect",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_CAP_CONN, hinst, nullptr);
    SendMessageW(st.chk_cap_conn, BM_SETCHECK, inout_settings->capture_on_connect ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 32;

    HWND lclip = CreateWindowExW(0, L"STATIC", L"Clipboard sharing (vdagent):", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 185, 20, dlg, nullptr, hinst, nullptr);
    st.cmb_clip = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        208, ycur, 236, 140, dlg, (HMENU)(INT_PTR)ID_SET_CMB_CLIP, hinst, nullptr);
    for (size_t i = 0u; i < RS_CLIP_MODE_COUNT; ++i) {
        SendMessageW(st.cmb_clip, CB_ADDSTRING, 0, (LPARAM)k_clip_items[i]);
    }
    SendMessageW(st.cmb_clip, CB_SETCURSEL, (WPARAM)inout_settings->clipboard_mode, 0);
    ycur += 32;

    st.chk_xfer = CreateWindowExW(0, L"BUTTON", L"Enable vdagent file upload / download",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_XFER, hinst, nullptr);
    SendMessageW(st.chk_xfer, BM_SETCHECK, inout_settings->file_xfer_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 28;

    HWND ldlp = CreateWindowExW(0, L"STATIC", L"Guest -> Host download policy:", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 185, 20, dlg, nullptr, hinst, nullptr);
    st.cmb_dl_pol = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        208, ycur, 236, 120, dlg, (HMENU)(INT_PTR)ID_SET_CMB_DL_POL, hinst, nullptr);
    for (size_t i = 0u; i < RS_DL_POLICY_COUNT; ++i) {
        SendMessageW(st.cmb_dl_pol, CB_ADDSTRING, 0, (LPARAM)k_dl_policy_items[i]);
    }
    SendMessageW(st.cmb_dl_pol, CB_SETCURSEL, (WPARAM)inout_settings->download_policy, 0);
    ycur += 32;

    HWND ldl = CreateWindowExW(0, L"STATIC", L"Download dir (blank=exe/downloads):", WS_CHILD | WS_VISIBLE,
        16, ycur + 4, 210, 20, dlg, nullptr, hinst, nullptr);
    wchar_t dlw[260] = { 0 };
    if (inout_settings->download_dir[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, inout_settings->download_dir, -1, dlw, 260);
    }
    st.edt_dl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", dlw,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        228, ycur, 216, 22, dlg, (HMENU)(INT_PTR)ID_SET_EDT_DL_DIR, hinst, nullptr);
    ycur += 32;

    st.chk_log_open = CreateWindowExW(0, L"BUTTON", L"Auto-open Log window on connection error",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_LOG_OPEN, hinst, nullptr);
    SendMessageW(st.chk_log_open, BM_SETCHECK, inout_settings->log_auto_open_on_error ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 26;

    st.chk_log_verb = CreateWindowExW(0, L"BUTTON", L"Verbose diagnostic logging",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        16, ycur, 420, 22, dlg, (HMENU)(INT_PTR)ID_SET_CHK_LOG_VERB, hinst, nullptr);
    SendMessageW(st.chk_log_verb, BM_SETCHECK, inout_settings->log_verbose ? BST_CHECKED : BST_UNCHECKED, 0);
    ycur += 38;

    HWND okb = CreateWindowExW(0, L"BUTTON", L"Save",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        266, ycur, 86, 28, dlg, (HMENU)(INT_PTR)IDOK, hinst, nullptr);
    HWND cnb = CreateWindowExW(0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        358, ycur, 86, 28, dlg, (HMENU)(INT_PTR)IDCANCEL, hinst, nullptr);

    HWND ctrls[] = {
        st.chk_tls, lcomp, st.cmb_comp, lscale, st.cmb_scale,
        st.chk_force, st.edt_fw, lx, st.edt_fh, st.chk_pin,
        st.chk_auto_cap, st.chk_cap_conn, lclip, st.cmb_clip,
        st.chk_xfer, ldlp, st.cmb_dl_pol, ldl, st.edt_dl, st.chk_log_open, st.chk_log_verb,
        okb, cnb,
    };
    for (size_t i = 0u; i < sizeof(ctrls) / sizeof(ctrls[0]); ++i) {
        if (ctrls[i] != nullptr) SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)font, FALSE);
    }

    SetFocus(st.chk_tls);
    rs_win_modal_run(dlg, owner, &st.done);
    return st.accepted;
}

#endif /* _WIN32 */
