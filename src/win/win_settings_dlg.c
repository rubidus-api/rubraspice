/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_settings_dlg.h"
#include "win_modal.h"
#include "win_resources.h"

#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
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
    ID_SET_CMB_HIDPI      = 6016,
    ID_SET_CHK_AUDIO_PB      = 6017,
    ID_SET_CHK_AUDIO_REC     = 6018,
    ID_SET_CHK_WEBDAV        = 6019,
    ID_SET_CHK_WEBDAV_RO     = 6020,
    ID_SET_EDT_WEBDAV_DIR    = 6021,
    ID_SET_BTN_WEBDAV_BROWSE = 6022,
    ID_SET_CHK_SMARTCARD     = 6023,
    ID_SET_CMB_RENDERER      = 6024,
};

typedef struct {
    HWND                 hwnd;
    rs_global_settings_t *settings;
    HFONT                font;
    bool                 accepted;
    bool                 done;

    HWND chk_tls;
    HWND lbl_comp;
    HWND cmb_comp;
    HWND lbl_scale;
    HWND cmb_scale;
    HWND lbl_hidpi;
    HWND cmb_hidpi;
    HWND lbl_renderer;
    HWND cmb_renderer;
    HWND chk_force;
    HWND edt_fw;
    HWND lbl_x;
    HWND edt_fh;
    HWND chk_pin;
    HWND chk_auto_cap;
    HWND chk_cap_conn;
    HWND lbl_clip;
    HWND cmb_clip;
    HWND chk_xfer;
    HWND lbl_dlp;
    HWND cmb_dl_pol;
    HWND lbl_dl;
    HWND edt_dl;
    HWND chk_audio_pb;
    HWND chk_audio_rec;
    HWND chk_webdav;
    HWND chk_webdav_ro;
    HWND lbl_webdav_dir;
    HWND edt_webdav_dir;
    HWND btn_webdav_browse;
    HWND chk_smartcard;
    HWND chk_log_open;
    HWND chk_log_verb;
    HWND btn_ok;
    HWND btn_cancel;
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

static const wchar_t *const k_hidpi_items[] = {
    L"Logical DIPs (Sync Host DPI)",
    L"Guest native pixels (Guest handles HiDPI)",
    L"Client UI only (Unscaled, ignore DPI move)",
};

static const wchar_t *const k_renderer_items[] = {
    L"Auto (Direct3D 11 / GDI fallback)",
    L"Direct3D 11 (DXGI)",
    L"Win32 GDI (Software)",
};

_Static_assert(sizeof(k_scale_items) / sizeof(k_scale_items[0]) == RS_SCALE_MODE_COUNT,
               "k_scale_items must match RS_SCALE_MODE_COUNT");
_Static_assert(sizeof(k_clip_items) / sizeof(k_clip_items[0]) == RS_CLIP_MODE_COUNT,
               "k_clip_items must match RS_CLIP_MODE_COUNT");
_Static_assert(sizeof(k_dl_policy_items) / sizeof(k_dl_policy_items[0]) == RS_DL_POLICY_COUNT,
               "k_dl_policy_items must match RS_DL_POLICY_COUNT");
_Static_assert(sizeof(k_hidpi_items) / sizeof(k_hidpi_items[0]) == RS_HIDPI_SYNC_COUNT,
               "k_hidpi_items must match RS_HIDPI_SYNC_COUNT");
_Static_assert(sizeof(k_renderer_items) / sizeof(k_renderer_items[0]) == RS_RENDERER_COUNT,
               "k_renderer_items must match RS_RENDERER_COUNT");

static void rs_sync_force_edits_enabled(rs_settings_dlg_state_t *st) {
    BOOL en = (SendMessageW(st->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED) ? TRUE : FALSE;
    EnableWindow(st->edt_fw, en);
    EnableWindow(st->edt_fh, en);
}

static void rs_sync_webdav_enabled(rs_settings_dlg_state_t *st) {
    BOOL en = (SendMessageW(st->chk_webdav, BM_GETCHECK, 0, 0) == BST_CHECKED) ? TRUE : FALSE;
    EnableWindow(st->chk_webdav_ro, en);
    EnableWindow(st->edt_webdav_dir, en);
    EnableWindow(st->btn_webdav_browse, en);
}

static void rs_settings_apply_layout(rs_settings_dlg_state_t *st, int dpi) {
    if (st == nullptr) return;
    HFONT new_font = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT f = (new_font != nullptr) ? new_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    const struct { HWND h; int x; int y; int w; int hgt; } items[] = {
        { st->chk_tls,      16,  14, 464,  24 },
        { st->lbl_comp,     16,  50, 205,  22 },
        { st->cmb_comp,    228,  46, 252, 180 },
        { st->lbl_scale,    16,  84, 205,  22 },
        { st->cmb_scale,   228,  80, 252, 180 },
        { st->lbl_hidpi,    16, 118, 205,  22 },
        { st->cmb_hidpi,   228, 114, 252, 150 },
        { st->lbl_renderer, 16, 152, 205,  22 },
        { st->cmb_renderer,228, 148, 252, 140 },
        { st->chk_force,    16, 182, 256,  24 },
        { st->edt_fw,      280, 182,  86,  26 },
        { st->lbl_x,       370, 185,  18,  22 },
        { st->edt_fh,      392, 182,  88,  26 },
        { st->chk_pin,      16, 218, 464,  24 },
        { st->chk_auto_cap, 16, 246, 464,  24 },
        { st->chk_cap_conn, 16, 274, 464,  24 },
        { st->lbl_clip,     16, 310, 205,  22 },
        { st->cmb_clip,    228, 306, 252, 150 },
        { st->chk_xfer,     16, 342, 464,  24 },
        { st->lbl_dlp,      16, 376, 205,  22 },
        { st->cmb_dl_pol,  228, 372, 252, 140 },
        { st->lbl_dl,       16, 410, 220,  22 },
        { st->edt_dl,      242, 406, 238,  26 },
        { st->chk_audio_pb,      16, 442, 224,  24 },
        { st->chk_audio_rec,    248, 442, 232,  24 },
        { st->chk_webdav,        16, 470, 238,  24 },
        { st->chk_webdav_ro,    260, 470, 220,  24 },
        { st->lbl_webdav_dir,    16, 503, 120,  22 },
        { st->edt_webdav_dir,   140, 500, 300,  26 },
        { st->btn_webdav_browse,446, 500,  34,  26 },
        { st->chk_smartcard,     16, 534, 464,  24 },
        { st->chk_log_open,      16, 562, 250,  24 },
        { st->chk_log_verb,     272, 562, 208,  24 },
        { st->btn_ok,           280, 598,  96,  32 },
        { st->btn_cancel,       384, 598,  96,  32 },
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
    if (st->font != nullptr) {
        DeleteObject(st->font);
    }
    st->font = new_font;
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
        if (LOWORD(wp) == ID_SET_CHK_WEBDAV) {
            rs_sync_webdav_enabled(st);
            return 0;
        }
        if (LOWORD(wp) == ID_SET_BTN_WEBDAV_BROWSE) {
            BROWSEINFOW bi = {
                .hwndOwner = hwnd,
                .lpszTitle = L"Select folder to share over SPICE WebDAV",
                .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE,
            };
            PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
            if (pidl != nullptr) {
                wchar_t picked[MAX_PATH] = { 0 };
                if (SHGetPathFromIDListW(pidl, picked)) {
                    SetWindowTextW(st->edt_webdav_dir, picked);
                }
                CoTaskMemFree(pidl);
            }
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
            LRESULT hi = SendMessageW(st->cmb_hidpi, CB_GETCURSEL, 0, 0);
            if (hi >= 0 && hi < RS_HIDPI_SYNC_COUNT) {
                out.hidpi_sync = (rs_hidpi_sync_t)hi;
            }
            LRESULT ri = SendMessageW(st->cmb_renderer, CB_GETCURSEL, 0, 0);
            if (ri >= 0 && ri < RS_RENDERER_COUNT) {
                out.renderer = (rs_renderer_mode_t)ri;
            }
            out.force_resolution = (SendMessageW(st->chk_force, BM_GETCHECK, 0, 0) == BST_CHECKED);
            wchar_t wb[16] = { 0 }, hb[16] = { 0 };
            GetWindowTextW(st->edt_fw, wb, 16);
            GetWindowTextW(st->edt_fh, hb, 16);
            uint32_t pw = 0u, ph = 0u;
            if (rs_win_parse_u32_strict(wb, 1u, 65535u, &pw)) out.forced_width = pw;
            if (rs_win_parse_u32_strict(hb, 1u, 65535u, &ph)) out.forced_height = ph;

            out.toolbar_pinned = (SendMessageW(st->chk_pin, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.auto_capture_fullscreen = (SendMessageW(st->chk_auto_cap, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.capture_on_connect = (SendMessageW(st->chk_cap_conn, BM_GETCHECK, 0, 0) == BST_CHECKED);

            LRESULT li = SendMessageW(st->cmb_clip, CB_GETCURSEL, 0, 0);
            if (li >= 0 && li < RS_CLIP_MODE_COUNT) {
                out.clipboard_mode = (rs_clipboard_mode_t)li;
            }
            out.file_xfer_enabled = (SendMessageW(st->chk_xfer, BM_GETCHECK, 0, 0) == BST_CHECKED);
            LRESULT dlpi = SendMessageW(st->cmb_dl_pol, CB_GETCURSEL, 0, 0);
            if (dlpi >= 0 && dlpi < RS_DL_POLICY_COUNT) {
                out.download_policy = (rs_download_policy_t)dlpi;
            }
            wchar_t dlw[260] = { 0 };
            GetWindowTextW(st->edt_dl, dlw, 260);
            if (dlw[0] == L'\0') {
                out.download_dir[0] = '\0';
            } else {
                int dl_n = WideCharToMultiByte(
                    CP_UTF8, 0, dlw, -1, out.download_dir, (int)sizeof(out.download_dir), nullptr, nullptr);
                if (dl_n <= 0) {
                    MessageBoxW(
                        hwnd,
                        L"Download directory path is too long (UTF-8 limit is 259 bytes).",
                        L"RubraSpice Settings",
                        MB_OK | MB_ICONWARNING);
                    return 0;
                }
            }

            out.audio_playback_enabled = (SendMessageW(st->chk_audio_pb, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.audio_record_enabled = (SendMessageW(st->chk_audio_rec, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.webdav_enabled = (SendMessageW(st->chk_webdav, BM_GETCHECK, 0, 0) == BST_CHECKED);
            out.webdav_readonly = (SendMessageW(st->chk_webdav_ro, BM_GETCHECK, 0, 0) == BST_CHECKED);
            wchar_t wdw[260] = { 0 };
            GetWindowTextW(st->edt_webdav_dir, wdw, 260);
            if (wdw[0] == L'\0') {
                out.webdav_share_dir[0] = '\0';
            } else {
                int wd_n = WideCharToMultiByte(
                    CP_UTF8, 0, wdw, -1, out.webdav_share_dir,
                    (int)sizeof(out.webdav_share_dir), nullptr, nullptr);
                if (wd_n <= 0) {
                    MessageBoxW(
                        hwnd,
                        L"WebDAV share folder path is too long (UTF-8 limit is 259 bytes).",
                        L"RubraSpice Settings",
                        MB_OK | MB_ICONWARNING);
                    return 0;
                }
            }
            out.smartcard_enabled = (SendMessageW(st->chk_smartcard, BM_GETCHECK, 0, 0) == BST_CHECKED);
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

    case WM_DPICHANGED:
        if (st != nullptr) {
            int new_dpi = HIWORD(wp);
            const RECT *r = (const RECT *)lp;
            if (r != nullptr) {
                SetWindowPos(
                    hwnd, nullptr,
                    r->left, r->top,
                    r->right - r->left, r->bottom - r->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            rs_settings_apply_layout(st, new_dpi);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;

    case WM_CLOSE:
        if (st != nullptr) {
            st->accepted = false;
            st->done = true;
        }
        return 0;

    case WM_DESTROY:
        if (st != nullptr && !st->done) {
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
    static const DWORD k_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    static const DWORD k_ex_style = WS_EX_DLGMODALFRAME;
    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int w = 0, h = 0;
    rs_win_adjust_window_size(
        rs_win_scale_px(496, odpi), rs_win_scale_px(644, odpi),
        k_style, k_ex_style, odpi, &w, &h);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        k_ex_style, k_cls, L"RubraSpice \u2014 Global Settings",
        k_style,
        x, y, w, h, owner, nullptr, hinst, &st);
    if (dlg == nullptr) return false;
    st.hwnd = dlg;

    rs_win_apply_window_icon(dlg, hinst);

    int dpi = rs_win_get_dpi(dlg);
    if (dpi != odpi) {
        rs_win_adjust_window_size(
            rs_win_scale_px(496, dpi), rs_win_scale_px(644, dpi),
            k_style, k_ex_style, dpi, &w, &h);
        if (owner != nullptr && GetWindowRect(owner, &or)) {
            x = or.left + ((or.right - or.left) - w) / 2;
            y = or.top + ((or.bottom - or.top) - h) / 2;
            SetWindowPos(dlg, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(dlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    st.chk_tls = CreateWindowExW(0, L"BUTTON", L"Default new profiles to Verified TLS",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_TLS, hinst, nullptr);
    SendMessageW(st.chk_tls, BM_SETCHECK, inout_settings->default_tls ? BST_CHECKED : BST_UNCHECKED, 0);

    st.lbl_comp = CreateWindowExW(0, L"STATIC", L"Preferred image compression:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_comp = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_COMP, hinst, nullptr);
    int sel_comp = 0;
    for (size_t i = 0u; i < sizeof(k_comp_items) / sizeof(k_comp_items[0]); ++i) {
        SendMessageW(st.cmb_comp, CB_ADDSTRING, 0, (LPARAM)k_comp_items[i].label);
        if (k_comp_items[i].val == inout_settings->preferred_compression) sel_comp = (int)i;
    }
    SendMessageW(st.cmb_comp, CB_SETCURSEL, (WPARAM)sel_comp, 0);

    st.lbl_scale = CreateWindowExW(0, L"STATIC", L"Default display scaling:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_scale = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_SCALE, hinst, nullptr);
    for (size_t i = 0u; i < RS_SCALE_MODE_COUNT; ++i) {
        SendMessageW(st.cmb_scale, CB_ADDSTRING, 0, (LPARAM)k_scale_items[i]);
    }
    SendMessageW(st.cmb_scale, CB_SETCURSEL, (WPARAM)inout_settings->scale_mode, 0);

    st.lbl_hidpi = CreateWindowExW(0, L"STATIC", L"Host <-> Guest HiDPI sync:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_hidpi = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_HIDPI, hinst, nullptr);
    for (size_t i = 0u; i < RS_HIDPI_SYNC_COUNT; ++i) {
        SendMessageW(st.cmb_hidpi, CB_ADDSTRING, 0, (LPARAM)k_hidpi_items[i]);
    }
    rs_hidpi_sync_t cur_hs = ((unsigned)inout_settings->hidpi_sync < (unsigned)RS_HIDPI_SYNC_COUNT)
        ? inout_settings->hidpi_sync : RS_HIDPI_SYNC_LOGICAL;
    SendMessageW(st.cmb_hidpi, CB_SETCURSEL, (WPARAM)cur_hs, 0);

    st.lbl_renderer = CreateWindowExW(0, L"STATIC", L"Display renderer:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_renderer = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_RENDERER, hinst, nullptr);
    for (size_t i = 0u; i < RS_RENDERER_COUNT; ++i) {
        SendMessageW(st.cmb_renderer, CB_ADDSTRING, 0, (LPARAM)k_renderer_items[i]);
    }
    rs_renderer_mode_t cur_rm = ((unsigned)inout_settings->renderer < (unsigned)RS_RENDERER_COUNT)
        ? inout_settings->renderer : RS_RENDERER_AUTO;
    SendMessageW(st.cmb_renderer, CB_SETCURSEL, (WPARAM)cur_rm, 0);

    st.chk_force = CreateWindowExW(0, L"BUTTON", L"Force guest resolution via vdagent:",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_FORCE_RES, hinst, nullptr);
    SendMessageW(st.chk_force, BM_SETCHECK, inout_settings->force_resolution ? BST_CHECKED : BST_UNCHECKED, 0);
    wchar_t fwb[16], fhb[16];
    _snwprintf(fwb, 16u, L"%u", (unsigned)inout_settings->forced_width);
    _snwprintf(fhb, 16u, L"%u", (unsigned)inout_settings->forced_height);
    st.edt_fw = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", fwb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_EDT_FORCE_W, hinst, nullptr);
    st.lbl_x = CreateWindowExW(0, L"STATIC", L"x", WS_CHILD | WS_VISIBLE | SS_CENTER,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.edt_fh = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", fhb,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_EDT_FORCE_H, hinst, nullptr);
    if (st.edt_fw != nullptr) SendMessageW(st.edt_fw, EM_LIMITTEXT, (WPARAM)5u, 0);
    if (st.edt_fh != nullptr) SendMessageW(st.edt_fh, EM_LIMITTEXT, (WPARAM)5u, 0);
    rs_sync_force_edits_enabled(&st);

    st.chk_pin = CreateWindowExW(0, L"BUTTON", L"Pin viewer toolbar by default",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_PIN_TB, hinst, nullptr);
    SendMessageW(st.chk_pin, BM_SETCHECK, inout_settings->toolbar_pinned ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_auto_cap = CreateWindowExW(0, L"BUTTON", L"Auto-enable Input Capture in Fullscreen",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_AUTO_CAP, hinst, nullptr);
    SendMessageW(st.chk_auto_cap, BM_SETCHECK, inout_settings->auto_capture_fullscreen ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_cap_conn = CreateWindowExW(0, L"BUTTON", L"Enable Input Capture automatically on connect",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_CAP_CONN, hinst, nullptr);
    SendMessageW(st.chk_cap_conn, BM_SETCHECK, inout_settings->capture_on_connect ? BST_CHECKED : BST_UNCHECKED, 0);

    st.lbl_clip = CreateWindowExW(0, L"STATIC", L"Clipboard sharing (vdagent):", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_clip = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_CLIP, hinst, nullptr);
    for (size_t i = 0u; i < RS_CLIP_MODE_COUNT; ++i) {
        SendMessageW(st.cmb_clip, CB_ADDSTRING, 0, (LPARAM)k_clip_items[i]);
    }
    SendMessageW(st.cmb_clip, CB_SETCURSEL, (WPARAM)inout_settings->clipboard_mode, 0);

    st.chk_xfer = CreateWindowExW(0, L"BUTTON", L"Enable vdagent file upload / download",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_XFER, hinst, nullptr);
    SendMessageW(st.chk_xfer, BM_SETCHECK, inout_settings->file_xfer_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    st.lbl_dlp = CreateWindowExW(0, L"STATIC", L"Guest -> Host download policy:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    st.cmb_dl_pol = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CMB_DL_POL, hinst, nullptr);
    for (size_t i = 0u; i < RS_DL_POLICY_COUNT; ++i) {
        SendMessageW(st.cmb_dl_pol, CB_ADDSTRING, 0, (LPARAM)k_dl_policy_items[i]);
    }
    SendMessageW(st.cmb_dl_pol, CB_SETCURSEL, (WPARAM)inout_settings->download_policy, 0);

    st.lbl_dl = CreateWindowExW(0, L"STATIC", L"Download dir (blank=exe/downloads):", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    wchar_t dlw[260] = { 0 };
    if (inout_settings->download_dir[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, inout_settings->download_dir, -1, dlw, 260);
    }
    st.edt_dl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", dlw,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_EDT_DL_DIR, hinst, nullptr);

    st.chk_audio_pb = CreateWindowExW(0, L"BUTTON", L"Audio Playback (WASAPI)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_AUDIO_PB, hinst, nullptr);
    SendMessageW(st.chk_audio_pb, BM_SETCHECK, inout_settings->audio_playback_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_audio_rec = CreateWindowExW(0, L"BUTTON", L"Mic Recording (WASAPI)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_AUDIO_REC, hinst, nullptr);
    SendMessageW(st.chk_audio_rec, BM_SETCHECK, inout_settings->audio_record_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_webdav = CreateWindowExW(0, L"BUTTON", L"Enable WebDAV folder sharing",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_WEBDAV, hinst, nullptr);
    SendMessageW(st.chk_webdav, BM_SETCHECK, inout_settings->webdav_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_webdav_ro = CreateWindowExW(0, L"BUTTON", L"Read-only share",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_WEBDAV_RO, hinst, nullptr);
    SendMessageW(st.chk_webdav_ro, BM_SETCHECK, inout_settings->webdav_readonly ? BST_CHECKED : BST_UNCHECKED, 0);

    st.lbl_webdav_dir = CreateWindowExW(0, L"STATIC", L"Shared folder:", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    wchar_t wdw[260] = { 0 };
    if (inout_settings->webdav_share_dir[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, inout_settings->webdav_share_dir, -1, wdw, 260);
    }
    st.edt_webdav_dir = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wdw,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_EDT_WEBDAV_DIR, hinst, nullptr);
    st.btn_webdav_browse = CreateWindowExW(0, L"BUTTON", L"...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_BTN_WEBDAV_BROWSE, hinst, nullptr);
    rs_sync_webdav_enabled(&st);

    st.chk_smartcard = CreateWindowExW(0, L"BUTTON", L"Enable Smartcard redirection (PC/SC)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_SMARTCARD, hinst, nullptr);
    SendMessageW(st.chk_smartcard, BM_SETCHECK, inout_settings->smartcard_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_log_open = CreateWindowExW(0, L"BUTTON", L"Auto-open Log on error",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_LOG_OPEN, hinst, nullptr);
    SendMessageW(st.chk_log_open, BM_SETCHECK, inout_settings->log_auto_open_on_error ? BST_CHECKED : BST_UNCHECKED, 0);

    st.chk_log_verb = CreateWindowExW(0, L"BUTTON", L"Verbose logging",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_SET_CHK_LOG_VERB, hinst, nullptr);
    SendMessageW(st.chk_log_verb, BM_SETCHECK, inout_settings->log_verbose ? BST_CHECKED : BST_UNCHECKED, 0);

    st.btn_ok = CreateWindowExW(0, L"BUTTON", L"Save",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDOK, hinst, nullptr);
    st.btn_cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDCANCEL, hinst, nullptr);

    rs_settings_apply_layout(&st, dpi);
    SetFocus(st.chk_tls);
    rs_win_modal_run(dlg, owner, &st.done);
    if (st.font != nullptr) {
        DeleteObject(st.font);
        st.font = nullptr;
    }
    return st.accepted;
}

#endif /* _WIN32 */
