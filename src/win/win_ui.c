/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui.h"
#include "win_info.h"
#include "win_log.h"
#include "win_modal.h"
#include "win_res_dlg.h"
#include "win_session.h"
#include "win_settings_dlg.h"

#include "proven.h"
#include "rs_inputs.h"
#include "rs_profiles.h"
#include "rs_settings.h"

#include "slit_gui.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define RS_IDI_APP_ICON 1

enum {
    ID_CONN_ROW_BASE     = 1000,
    ID_CONN_EDIT_NAME    = 2001,
    ID_CONN_EDIT_HOST    = 2002,
    ID_CONN_EDIT_PORT    = 2003,
    ID_CONN_CHK_TLS      = 2004,
    ID_CONN_EDIT_CA      = 2005,
    ID_CONN_BTN_BROWSE   = 2006,
    ID_CONN_BTN_CONN     = 2010,
    ID_CONN_BTN_SAVE     = 2011,
    ID_CONN_BTN_NEW      = 2012,
    ID_CONN_BTN_DEL      = 2013,
    ID_CONN_BTN_SETTINGS = 2014,
    ID_CONN_BTN_LOG      = 2015,

    ID_TB_PIN            = 3001,
    ID_TB_FIT            = 3002,
    ID_TB_KEY            = 3003,
    ID_TB_CLIP           = 3004,
    ID_TB_DISCONNECT     = 3005,
    ID_TB_RES            = 3006,
    ID_TB_UP             = 3007,
    ID_TB_DN             = 3008,

    ID_SYS_INFO          = 0x0010,
    ID_SYS_MESSAGES      = 0x0020,
    ID_SYS_SETTINGS      = 0x0030,
    ID_SYS_FULLSCREEN    = 0x0040,
    ID_SYS_CAD           = 0x0050,
    ID_SYS_CANCEL_XFER   = 0x0060,

    IDT_TB_AUTOHIDE      = 1,
    IDT_AUTO_RESIZE      = 2,

    WM_APP_TOGGLE_CAPTURE    = (WM_APP + 10),
    WM_APP_TOGGLE_FULLSCREEN = (WM_APP + 11),
    WM_APP_SEND_CAD          = (WM_APP + 12),
};

static const wchar_t k_key_tooltip[] =
    L"Passthrough Input (Ctrl+Alt+F12)\r\n"
    L"\r\n"
    L"Locks the mouse pointer inside the viewer area (for relative mouse mode) "
    L"and forwards Windows system keys (Win, Alt+Tab, Alt+Esc, Alt+F4, PrintScreen) "
    L"directly to the remote VM instead of your local desktop.\r\n"
    L"\r\n"
    L"Shortcuts:\r\n"
    L"  Ctrl+Alt+F12         Toggle Passthrough Input on/off\r\n"
    L"  Ctrl+Alt+Enter       Toggle Fullscreen\r\n"
    L"  Ctrl+Alt+End / Ins   Send Ctrl+Alt+Del to guest";

typedef struct rs_viewer_win rs_viewer_win_t;

struct rs_win_app {
    HINSTANCE            hinst;
    proven_allocator_t   alloc;
    wchar_t              ini_path[1024];
    rs_profile_list_t    profiles;
    rs_global_settings_t settings;
    rs_clipboard_mode_t  last_active_clip_mode;
    int                  selected_idx;

    wchar_t              edit_name[RS_PROFILE_NAME_CAP];
    wchar_t              edit_host[RS_PROFILE_HOST_CAP];
    wchar_t              edit_port[16];
    wchar_t              edit_ca[RS_PROFILE_CA_CAP];
    bool                 edit_tls;

    slit_gui_win        *conn_win;
    rs_viewer_win_t     *viewer;
};

struct rs_viewer_win {
    rs_win_app_t        *app;
    wchar_t              prof_name[RS_PROFILE_NAME_CAP];
    HWND                 hwnd;
    HWND                 tb_hwnd;
    HWND                 tb_tooltip;
    slit_gui_win        *tb_slit;
    rs_win_session_t    *sess;

    bool                 tb_pinned;
    bool                 tb_floating_vis;
    int                  tb_wheel_acc;
    RECT                 tb_key_rect;
    RECT                 tb_clip_rect;
    wchar_t              tb_clip_tip[256];

    rs_scale_mode_t      scale_mode;
    int32_t              scroll_x;
    int32_t              scroll_y;
    bool                 in_scroll_sync;
    bool                 captured;
    bool                 fullscreen;
    bool                 saved_tb_pinned;
    bool                 disconnecting;
    int                  modal_depth;
    bool                 close_pending;
    bool                 close_show_list;
    bool                 clip_listening;
    bool                 clip_self_update;
    DWORD                last_self_clip_seq;
    bool                 error_log_opened;

    WINDOWPLACEMENT      saved_wp;
    DWORD                saved_style;
    DWORD                saved_exstyle;

    HHOOK                kbd_hook;
    bool                 hook_lctrl;
    bool                 hook_rctrl;
    bool                 hook_lalt;
    bool                 hook_ralt;
    uint32_t             suppressed_hotkey_vk;

    uint32_t             last_gw;
    uint32_t             last_gh;

    uint64_t             cursor_gen;
    HCURSOR              guest_cursor;
    bool                 cursor_visible;

    bool                 have_last_pt;
    POINT                last_pt;
};

static rs_viewer_win_t *g_hook_viewer = nullptr;

static bool rs_wide_to_utf8(const wchar_t *ws, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return false;
    out[0] = '\0';
    if (ws == nullptr || ws[0] == L'\0') return true;
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, (int)cap, nullptr, nullptr);
    return n > 0;
}

static void rs_utf8_to_wide(const char *s, wchar_t *out, size_t cap) {
    if (out == nullptr || cap == 0u) return;
    out[0] = L'\0';
    if (s == nullptr || s[0] == '\0') return;
    (void)MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)cap);
    out[cap - 1u] = L'\0';
}

static bool rs_build_localappdata_path(const wchar_t *leaf, wchar_t *out, size_t cap) {
    if (out == nullptr || cap < 16u || leaf == nullptr) return false;
    out[0] = L'\0';
    wchar_t base[512] = { 0 };
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, 512u);
    if (n == 0u || n >= 512u) return false;
    wchar_t dir[544] = { 0 };
    int dn = _snwprintf(dir, 544u, L"%ls\\RubraSpice", base);
    if (dn <= 0 || dn >= 544) return false;
    if (!CreateDirectoryW(dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    int fn = _snwprintf(out, cap, L"%ls\\%ls", dir, leaf);
    if (fn <= 0 || (size_t)fn >= cap) {
        out[0] = L'\0';
        return false;
    }
    return true;
}

static void rs_init_ini_path(rs_win_app_t *app) {
    app->ini_path[0] = L'\0';
    wchar_t exe_w[1024] = { 0 };
    DWORD n = GetModuleFileNameW(nullptr, exe_w, 1024u);
    if (n > 0u && n < 1024u) {
        char exe_u8[2048];
        char ini_u8[2048];
        if (rs_wide_to_utf8(exe_w, exe_u8, sizeof(exe_u8)) &&
            proven_is_ok(rs_profiles_sibling_path(
                proven_u8str_view_from_cstr(exe_u8),
                PROVEN_LIT("rubraspice.ini"),
                ini_u8,
                sizeof(ini_u8)))) {
            rs_utf8_to_wide(ini_u8, app->ini_path, 1024u);
            if (app->ini_path[0] != L'\0') return;
        }
    }
    (void)rs_build_localappdata_path(L"rubraspice.ini", app->ini_path, 1024u);
}

static void rs_load_config_from_disk(rs_win_app_t *app) {
    rs_profile_list_init(&app->profiles);
    rs_settings_defaults(&app->settings);
    app->last_active_clip_mode = RS_CLIP_BIDIRECTIONAL;
    if (app->ini_path[0] == L'\0') return;

    HANDLE hf = CreateFileW(
        app->ini_path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER fsz = { 0 };
    if (GetFileSizeEx(hf, &fsz) && fsz.QuadPart > 0 && fsz.QuadPart <= 1024 * 1024) {
        proven_result_mem_mut_t buf = app->alloc.alloc_fn(app->alloc.ctx, (size_t)fsz.QuadPart, 1u);
        if (proven_is_ok(buf.err)) {
            DWORD got = 0u;
            if (ReadFile(hf, buf.value.ptr, (DWORD)fsz.QuadPart, &got, nullptr) &&
                got == (DWORD)fsz.QuadPart) {
                rs_profile_list_t parsed_prof;
                rs_global_settings_t parsed_set;
                if (proven_is_ok(rs_config_parse(
                        &parsed_prof,
                        &parsed_set,
                        (proven_u8str_view_t){ .ptr = buf.value.ptr, .size = got }))) {
                    app->profiles = parsed_prof;
                    app->settings = parsed_set;
                    if (parsed_set.clipboard_mode != RS_CLIP_OFF) {
                        app->last_active_clip_mode = parsed_set.clipboard_mode;
                    }
                }
            }
            app->alloc.free_fn(app->alloc.ctx, buf.value.ptr);
        }
    }
    CloseHandle(hf);
}

static bool rs_save_config_to_disk(rs_win_app_t *app) {
    if (app == nullptr || app->ini_path[0] == L'\0') return false;
    proven_u8str_t formatted = { 0 };
    if (!proven_is_ok(rs_config_format(&app->profiles, &app->settings, app->alloc, &formatted))) {
        return false;
    }
    proven_u8str_view_t fv = proven_u8str_as_view(&formatted);
    HANDLE hf = CreateFileW(
        app->ini_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    DWORD werr = 0u;
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0u;
        ok = (fv.size == 0u) ||
             (WriteFile(hf, fv.ptr, (DWORD)fv.size, &wrote, nullptr) && wrote == (DWORD)fv.size);
        if (!ok) werr = GetLastError();
        CloseHandle(hf);
    } else {
        werr = GetLastError();
    }
    if (!ok) {
        rs_win_log_appendf_utf8("ERROR", "[Config] Failed to write rubraspice.ini (Win32 error %lu)",
                                (unsigned long)werr);
    }
    proven_u8str_destroy(app->alloc, &formatted);
    return ok;
}

static void rs_load_editor_from_selected(rs_win_app_t *app) {
    if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
        const rs_profile_t *p = &app->profiles.items[app->selected_idx];
        rs_utf8_to_wide(p->name, app->edit_name, RS_PROFILE_NAME_CAP);
        rs_utf8_to_wide(p->host, app->edit_host, RS_PROFILE_HOST_CAP);
        _snwprintf(app->edit_port, 16u, L"%u", (unsigned)p->port);
        app->edit_port[15] = L'\0';
        app->edit_tls = p->use_tls;
        rs_utf8_to_wide(p->ca_path, app->edit_ca, RS_PROFILE_CA_CAP);
    } else {
        app->edit_name[0] = L'\0';
        app->edit_host[0] = L'\0';
        wcscpy(app->edit_port, L"5900");
        app->edit_tls = app->settings.default_tls;
        app->edit_ca[0] = L'\0';
    }
}

static bool rs_build_profile_from_editor(const rs_win_app_t *app, rs_profile_t *out) {
    memset(out, 0, sizeof(*out));
    if (!rs_wide_to_utf8(app->edit_name, out->name, sizeof(out->name))) return false;
    if (!rs_wide_to_utf8(app->edit_host, out->host, sizeof(out->host))) return false;
    if (!rs_wide_to_utf8(app->edit_ca, out->ca_path, sizeof(out->ca_path))) return false;
    wchar_t *endp = nullptr;
    unsigned long p = wcstoul(app->edit_port, &endp, 10);
    if (endp == app->edit_port || *endp != L'\0' || p == 0ul || p > 65535ul) return false;
    out->port = (uint16_t)p;
    out->use_tls = app->edit_tls;
    return proven_is_ok(rs_profile_validate(out));
}

/* ---- Masked Password Modal ---- */
typedef struct {
    HWND     hwnd;
    HWND     edit;
    bool     accepted;
    bool     done;
    wchar_t  pw_buf[256];
} rs_pw_modal_t;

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
            GetWindowTextW(m->edit, m->pw_buf, 256);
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
    case WM_CLOSE:
        if (m != nullptr) {
            m->accepted = false;
            m->done = true;
        }
        return 0;
    case WM_DESTROY:
        if (m != nullptr) {
            if (m->edit != nullptr && IsWindow(m->edit)) {
                SetWindowTextW(m->edit, L"");
            }
            m->accepted = false;
            m->done = true;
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

static void rs_apply_window_icon(HWND hwnd, HINSTANCE hinst) {
    if (hwnd == nullptr || hinst == nullptr) return;
    HICON big = (HICON)LoadImageW(
        hinst, MAKEINTRESOURCEW(RS_IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
        LR_DEFAULTCOLOR | LR_SHARED);
    HICON small = (HICON)LoadImageW(
        hinst, MAKEINTRESOURCEW(RS_IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_SHARED);
    if (big != nullptr) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small != nullptr) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
}

static bool rs_prompt_password_modal(
    HINSTANCE hinst,
    HWND owner,
    const wchar_t *host_label,
    char *out_pw_utf8,
    size_t out_cap) {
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
    int w = 360, h = 155;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        k_cls,
        L"SPICE Authentication",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h,
        owner,
        nullptr,
        hinst,
        &st);
    if (dlg == nullptr) return false;
    rs_apply_window_icon(dlg, hinst);
    st.hwnd = dlg;

    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    wchar_t prompt[192];
    _snwprintf(prompt, 192u, L"Password for %ls:", host_label ? host_label : L"host");
    prompt[191] = L'\0';

    HWND lbl = CreateWindowExW(0, L"STATIC", prompt, WS_CHILD | WS_VISIBLE,
                               14, 14, 324, 20, dlg, nullptr, hinst, nullptr);
    st.edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
        14, 40, 324, 24, dlg, (HMENU)101, hinst, nullptr);
    HWND okb = CreateWindowExW(
        0, L"BUTTON", L"Connect",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        166, 80, 82, 26, dlg, (HMENU)IDOK, hinst, nullptr);
    HWND cnb = CreateWindowExW(
        0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        256, 80, 82, 26, dlg, (HMENU)IDCANCEL, hinst, nullptr);

    SendMessageW(lbl, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(st.edit, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(okb, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(cnb, WM_SETFONT, (WPARAM)font, FALSE);

    SendMessageW(st.edit, EM_LIMITTEXT, (WPARAM)255u, 0);
    SetFocus(st.edit);
    rs_win_modal_run(dlg, owner, &st.done);

    bool ok = st.accepted && rs_wide_to_utf8(st.pw_buf, out_pw_utf8, out_cap);
    SecureZeroMemory(st.pw_buf, sizeof(st.pw_buf));
    return ok;
}

/* ---- Toolbar Compact Spacing, Layout & Tooltips ---- */
typedef struct {
    int id;
    const wchar_t *label;
    bool is_check;
} rs_tb_item_spec_t;

static const rs_tb_item_spec_t k_tb_items[8] = {
    { ID_TB_PIN,        L"Pin",        true  },
    { ID_TB_FIT,        L"Fit",        true  },
    { ID_TB_KEY,        L"Key",        true  },
    { ID_TB_CLIP,       L"Clip.",      true  },
    { ID_TB_DISCONNECT, L"Disconnect", false },
    { ID_TB_RES,        L"Res.",       false },
    { ID_TB_UP,         L"Up",         false },
    { ID_TB_DN,         L"Dn",         false },
};

static int rs_align_up_i32(int v, int align) {
    return (align > 0 && v > 0) ? ((v + align - 1) / align * align) : v;
}

/* Compute tab-stop-aligned compact widths (in DIPs) and exact rects so gaps stay uniform (~4px). */
static void rs_tb_compute_geometry(rs_viewer_win_t *vw, int out_dips[8]) {
    for (int i = 0; i < 8; ++i) out_dips[i] = 48;
    if (vw == nullptr || vw->tb_slit == nullptr || vw->tb_hwnd == nullptr) return;

    UINT dpi_u = GetDpiForWindow(vw->tb_hwnd);
    int dpi = (dpi_u > 0u) ? (int)dpi_u : 96;

    NONCLIENTMETRICSW nm = { .cbSize = sizeof(nm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(nm), &nm, 0);
    LOGFONTW lf = nm.lfMessageFont;
    lf.lfHeight = -slit_gui_px(vw->tb_slit, 11);
    lf.lfWidth = 0;
    lf.lfWeight = FW_NORMAL;
    HFONT f = CreateFontIndirectW(&lf);

    HDC dc = GetDC(vw->tb_hwnd);
    HGDIOBJ oldf = (dc && f) ? SelectObject(dc, f) : nullptr;
    SIZE sw = { 0 }, sh = { 0 }, s0 = { 0 }, sg = { 0 }, ssp = { 0 };
    int text_h = slit_gui_px(vw->tb_slit, 12);
    int check_prefix = slit_gui_px(vw->tb_slit, 14);
    int text_w[8] = { 0 };
    if (dc) {
        GetTextExtentPoint32W(dc, L"W", 1, &sw);
        GetTextExtentPoint32W(dc, L"\xD55C", 1, &sh);
        GetTextExtentPoint32W(dc, L"0", 1, &s0);
        text_h = sw.cy;
        GetTextExtentPoint32W(dc, L"\x2611", 1, &sg);
        GetTextExtentPoint32W(dc, L" ", 1, &ssp);
        check_prefix = sg.cx + ssp.cx;
        for (int i = 0; i < 8; ++i) {
            SIZE sz = { 0 };
            GetTextExtentPoint32W(dc, k_tb_items[i].label, (int)wcslen(k_tb_items[i].label), &sz);
            text_w[i] = sz.cx;
        }
    }
    if (oldf) SelectObject(dc, oldf);
    if (dc) ReleaseDC(vw->tb_hwnd, dc);
    if (f) DeleteObject(f);

    int cell = sw.cx > sh.cx ? sw.cx : sh.cx;
    if (s0.cx > cell) cell = s0.cx;
    if (cell <= 0) cell = slit_gui_px(vw->tb_slit, 11);
    int tab = 4 * cell;
    int gap = slit_gui_px(vw->tb_slit, 4);
    int pad = slit_gui_px(vw->tb_slit, 6);
    int line_h = text_h + slit_gui_px(vw->tb_slit, 8);

    RECT tbr = { 0 };
    GetClientRect(vw->tb_hwnd, &tbr);
    int full_w = tbr.right - tbr.left;
    int avail_w = full_w;
    if (avail_w < tab) avail_w = tab;

    int px_w[8];
    for (int i = 0; i < 8; ++i) {
        int needed = text_w[i] + (k_tb_items[i].is_check ? check_prefix : 0) + 2 * pad;
        int k = 1;
        while (k * tab - gap < needed && k < 12) ++k;
        int target_px = k * tab - gap;
        if (target_px < needed) target_px = needed;
        int dip = (target_px * 96) / dpi;
        while (dip > 16 && MulDiv(dip, dpi, 96) > target_px) --dip;
        if (dip < 20) dip = 20;
        out_dips[i] = dip;
        px_w[i] = slit_gui_px(vw->tb_slit, dip);
    }

    /* Compute flow rects cleanly (retrying beside scrollbar if wrapped) */
    int lines = 1;
    for (int pass = 0; pass < 2; ++pass) {
        int w_lim = (pass == 0) ? full_w : (full_w - slit_gui_px(vw->tb_slit, 16));
        if (w_lim < 0) w_lim = 0;
        int x = 0, line = 0;
        bool on_line = false;
        for (int i = 0; i < 8; ++i) {
            int nx = on_line ? rs_align_up_i32(x + gap, tab) : 0;
            if (on_line && nx + px_w[i] > w_lim) {
                ++line;
                nx = 0;
            }
            RECT r = { nx, line * line_h, nx + px_w[i], (line + 1) * line_h };
            if (k_tb_items[i].id == ID_TB_KEY) vw->tb_key_rect = r;
            if (k_tb_items[i].id == ID_TB_CLIP) vw->tb_clip_rect = r;
            x = nx + px_w[i];
            on_line = true;
        }
        lines = line + 1;
        if (lines <= 1) break;
    }
}

static void rs_tb_sync_tooltips(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr || vw->tb_tooltip == nullptr) return;
    int dips[8];
    rs_tb_compute_geometry(vw, dips);

    bool vd_ok = rs_win_session_is_vdagent_connected(vw->sess);
    if (!vd_ok) {
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Inactive)\r\n\r\n"
                   L"Waiting for SPICE vdagent inside the guest VM. "
                   L"Install/start spice-vdagentd in the guest to enable clipboard and file transfer.");
    } else if (vw->app->settings.clipboard_mode == RS_CLIP_OFF) {
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Paused)\r\n\r\n"
                   L"Guest vdagent is connected, but clipboard sharing is currently toggled OFF. "
                   L"Click Clip. to resume text sync.");
    } else {
        const char *mname = rs_clipboard_mode_name(vw->app->settings.clipboard_mode);
        wchar_t wm[64] = { 0 };
        rs_utf8_to_wide(mname, wm, 64u);
        _snwprintf(vw->tb_clip_tip, 256u,
                   L"Clipboard Sync (Active: %ls)\r\n\r\n"
                   L"Guest vdagent is connected and UTF-8 clipboard synchronization is active. "
                   L"Click Clip. to pause or resume.",
                   wm);
    }
    vw->tb_clip_tip[255] = L'\0';

    TOOLINFOW ti_key = {
        .cbSize = sizeof(ti_key),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_KEY,
        .rect = vw->tb_key_rect,
    };
    SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti_key);

    TOOLINFOW ti_clip = {
        .cbSize = sizeof(ti_clip),
        .hwnd = vw->tb_hwnd,
        .uId = (UINT_PTR)ID_TB_CLIP,
        .rect = vw->tb_clip_rect,
        .lpszText = vw->tb_clip_tip,
    };
    SendMessageW(vw->tb_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti_clip);
    SendMessageW(vw->tb_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti_clip);
}

static int rs_tb_total_width_px(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_slit == nullptr) return 520;
    int dips[8];
    rs_tb_compute_geometry((rs_viewer_win_t *)vw, dips);
    int sum = 0;
    for (int i = 0; i < 8; ++i) {
        sum += slit_gui_px(vw->tb_slit, dips[i]) + slit_gui_px(vw->tb_slit, 8);
    }
    return sum + slit_gui_px(vw->tb_slit, 8);
}

static int rs_viewer_top_inset(const rs_viewer_win_t *vw) {
    if (vw != nullptr && vw->tb_pinned && vw->tb_slit != nullptr) {
        return slit_gui_px(vw->tb_slit, 34);
    }
    return 0;
}

static rs_viewport_layout_t rs_viewer_layout_calc(
    const rs_viewer_win_t *vw,
    int cw,
    int ch,
    uint32_t gw,
    uint32_t gh) {
    int top_inset = rs_viewer_top_inset(vw);
    return rs_compute_viewport_layout(
        vw->scale_mode, cw, ch, gw, gh, top_inset, vw->scroll_x, vw->scroll_y);
}

static void rs_viewer_sync_scrollbars(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->in_scroll_sync) return;
    vw->in_scroll_sync = true;

    uint32_t gw = 0u, gh = 0u;
    bool has_sz = (vw->sess != nullptr && rs_win_session_get_surface_size(vw->sess, &gw, &gh));
    if (vw->scale_mode != RS_SCALE_ONE_TO_ONE || !has_sz) {
        vw->scroll_x = 0;
        vw->scroll_y = 0;
        ShowScrollBar(vw->hwnd, SB_BOTH, FALSE);
        vw->in_scroll_sync = false;
        return;
    }

    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    int top_inset = rs_viewer_top_inset(vw);
    int avail_h = ch - top_inset;
    if (avail_h < 1) avail_h = 1;
    if (cw < 1) cw = 1;

    if ((int)gw > cw) {
        int max_x = (int)gw - cw;
        if (vw->scroll_x < 0) vw->scroll_x = 0;
        if (vw->scroll_x > max_x) vw->scroll_x = max_x;
        SCROLLINFO si = {
            .cbSize = sizeof(si),
            .fMask = SIF_RANGE | SIF_PAGE | SIF_POS,
            .nMin = 0,
            .nMax = (int)gw - 1,
            .nPage = (UINT)cw,
            .nPos = vw->scroll_x,
        };
        ShowScrollBar(vw->hwnd, SB_HORZ, TRUE);
        SetScrollInfo(vw->hwnd, SB_HORZ, &si, TRUE);
    } else {
        vw->scroll_x = 0;
        ShowScrollBar(vw->hwnd, SB_HORZ, FALSE);
    }

    if ((int)gh > avail_h) {
        int max_y = (int)gh - avail_h;
        if (vw->scroll_y < 0) vw->scroll_y = 0;
        if (vw->scroll_y > max_y) vw->scroll_y = max_y;
        SCROLLINFO si = {
            .cbSize = sizeof(si),
            .fMask = SIF_RANGE | SIF_PAGE | SIF_POS,
            .nMin = 0,
            .nMax = (int)gh - 1,
            .nPage = (UINT)avail_h,
            .nPos = vw->scroll_y,
        };
        ShowScrollBar(vw->hwnd, SB_VERT, TRUE);
        SetScrollInfo(vw->hwnd, SB_VERT, &si, TRUE);
    } else {
        vw->scroll_y = 0;
        ShowScrollBar(vw->hwnd, SB_VERT, FALSE);
    }

    vw->in_scroll_sync = false;
}

static void rs_viewer_layout_toolbar(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr || vw->tb_slit == nullptr) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right - cr.left;
    int tb_h = slit_gui_px(vw->tb_slit, 34);
    if (vw->tb_pinned) {
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, 0, 0, cw, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else if (vw->tb_floating_vis) {
        int want_w = rs_tb_total_width_px(vw);
        int tb_w = (cw < want_w) ? cw : want_w;
        int x = (cw - tb_w) / 2;
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, x, 0, tb_w, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else {
        ShowWindow(vw->tb_hwnd, SW_HIDE);
    }
    rs_tb_sync_tooltips(vw);
}

static void rs_viewer_update_title(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    wchar_t title[192];
    if (vw->last_gw > 0u && vw->last_gh > 0u) {
        _snwprintf(title, 192u, L"RubraSpice \u2014 %ls (%ux%u)",
                   vw->prof_name, (unsigned)vw->last_gw, (unsigned)vw->last_gh);
    } else {
        _snwprintf(title, 192u, L"RubraSpice \u2014 %ls", vw->prof_name);
    }
    title[191] = L'\0';
    SetWindowTextW(vw->hwnd, title);
}

static void rs_viewer_sync_info_ctx(const rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->hwnd == nullptr) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    rs_win_info_update_context(
        vw->sess, &vw->app->settings, vw->scale_mode,
        cr.right - cr.left, cr.bottom - cr.top);
}

static LRESULT CALLBACK rs_ll_kbd_proc(int code, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = g_hook_viewer;
    if (code == HC_ACTION && vw != nullptr && !vw->disconnecting &&
        (vw->captured || vw->fullscreen) &&
        GetForegroundWindow() == vw->hwnd) {
        const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lp;
        if (kb != nullptr && (kb->flags & LLKHF_INJECTED) == 0u) {
            bool is_down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
            bool is_up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
            if (is_down || is_up) {
                switch (kb->vkCode) {
                case VK_LCONTROL: vw->hook_lctrl = is_down; break;
                case VK_RCONTROL: vw->hook_rctrl = is_down; break;
                case VK_LMENU:    vw->hook_lalt = is_down; break;
                case VK_RMENU:    vw->hook_ralt = is_down; break;
                default: break;
                }
                bool ctrl = vw->hook_lctrl || vw->hook_rctrl;
                bool alt = vw->hook_lalt || vw->hook_ralt;
                if (is_down && ctrl && alt) {
                    if (kb->vkCode == VK_F12) {
                        vw->suppressed_hotkey_vk = VK_F12;
                        PostMessageW(vw->hwnd, WM_APP_TOGGLE_CAPTURE, 0, 0);
                        return 1;
                    }
                    if (kb->vkCode == VK_RETURN) {
                        vw->suppressed_hotkey_vk = VK_RETURN;
                        PostMessageW(vw->hwnd, WM_APP_TOGGLE_FULLSCREEN, 0, 0);
                        return 1;
                    }
                    if (kb->vkCode == VK_END || kb->vkCode == VK_INSERT) {
                        vw->suppressed_hotkey_vk = (uint32_t)kb->vkCode;
                        PostMessageW(vw->hwnd, WM_APP_SEND_CAD, 0, 0);
                        return 1;
                    }
                }
                if (is_up && vw->suppressed_hotkey_vk != 0u &&
                    kb->vkCode == vw->suppressed_hotkey_vk) {
                    vw->suppressed_hotkey_vk = 0u;
                    return 1;
                }
                if (vw->sess != nullptr) {
                    uint32_t sc = rs_win_llhook_to_xt_scancode(
                        (uint32_t)kb->vkCode,
                        (uint32_t)kb->scanCode,
                        (kb->flags & LLKHF_EXTENDED) != 0u);
                    if (sc != 0u) {
                        rs_win_input_cmd_t cmd = {
                            .kind = is_down ? RS_INP_CMD_KEY_DOWN : RS_INP_CMD_KEY_UP,
                            .u1 = sc,
                        };
                        rs_win_session_enqueue_input(vw->sess, &cmd);
                    }
                }
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

static void rs_viewer_sync_kbd_hook(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    bool want = !vw->disconnecting && vw->hwnd != nullptr &&
                (vw->captured || vw->fullscreen) &&
                GetForegroundWindow() == vw->hwnd;
    if (want && vw->kbd_hook == nullptr) {
        vw->hook_lctrl = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
        vw->hook_rctrl = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        vw->hook_lalt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        vw->hook_ralt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
        vw->suppressed_hotkey_vk = 0u;
        g_hook_viewer = vw;
        vw->kbd_hook = SetWindowsHookExW(WH_KEYBOARD_LL, rs_ll_kbd_proc, vw->app->hinst, 0u);
        if (vw->kbd_hook == nullptr) {
            g_hook_viewer = nullptr;
        }
    } else if (!want && vw->kbd_hook != nullptr) {
        UnhookWindowsHookEx(vw->kbd_hook);
        vw->kbd_hook = nullptr;
        vw->hook_lctrl = false;
        vw->hook_rctrl = false;
        vw->hook_lalt = false;
        vw->hook_ralt = false;
        vw->suppressed_hotkey_vk = 0u;
        if (g_hook_viewer == vw) g_hook_viewer = nullptr;
    }
}

static void rs_viewer_send_ctrl_alt_del(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr) return;
    rs_win_input_cmd_t rel = { .kind = RS_INP_CMD_RELEASE_ALL };
    rs_win_session_enqueue_input(vw->sess, &rel);
    rs_win_input_cmd_t cad = { .kind = RS_INP_CMD_CTRL_ALT_DEL };
    rs_win_session_enqueue_input(vw->sess, &cad);
}

static void rs_viewer_release_capture(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->captured) {
        vw->captured = false;
        ClipCursor(nullptr);
        ReleaseCapture();
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    }
    rs_viewer_sync_kbd_hook(vw);
    if (vw->sess != nullptr) {
        rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_RELEASE_ALL };
        rs_win_session_enqueue_input(vw->sess, &cmd);
    }
}

static void rs_viewer_update_capture(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr) return;
    if (enable) {
        RECT cr;
        GetClientRect(vw->hwnd, &cr);
        POINT tl = { cr.left, cr.top };
        POINT br = { cr.right, cr.bottom };
        ClientToScreen(vw->hwnd, &tl);
        ClientToScreen(vw->hwnd, &br);
        RECT sr = { tl.x, tl.y, br.x, br.y };
        vw->captured = true;
        vw->have_last_pt = false;
        ClipCursor(&sr);
        SetFocus(vw->hwnd);
    } else if (vw->captured) {
        rs_viewer_release_capture(vw);
    }
    rs_viewer_sync_kbd_hook(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
}

static void rs_viewer_set_fullscreen(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr || vw->hwnd == nullptr || vw->fullscreen == enable) return;
    if (enable) {
        vw->saved_wp.length = sizeof(vw->saved_wp);
        (void)GetWindowPlacement(vw->hwnd, &vw->saved_wp);
        vw->saved_style = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_STYLE);
        vw->saved_exstyle = (DWORD)GetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE);
        vw->saved_tb_pinned = vw->tb_pinned;

        MONITORINFO mi = { .cbSize = sizeof(mi) };
        HMONITOR mon = MonitorFromWindow(vw->hwnd, MONITOR_DEFAULTTONEAREST);
        RECT rc = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (GetMonitorInfoW(mon, &mi)) {
            rc = mi.rcMonitor;
        }

        vw->fullscreen = true;
        vw->tb_pinned = false;
        vw->tb_floating_vis = false;
        SetWindowLongPtrW(vw->hwnd, GWL_STYLE, (LONG_PTR)(WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN));
        SetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE, (LONG_PTR)WS_EX_APPWINDOW);
        SetWindowPos(
            vw->hwnd, HWND_TOP,
            rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        rs_viewer_layout_toolbar(vw);
        if (vw->app->settings.auto_capture_fullscreen) {
            rs_viewer_update_capture(vw, true);
        }
    } else {
        rs_viewer_release_capture(vw);
        vw->fullscreen = false;
        vw->tb_pinned = vw->saved_tb_pinned;
        vw->tb_floating_vis = false;
        SetWindowLongPtrW(vw->hwnd, GWL_STYLE, (LONG_PTR)vw->saved_style);
        SetWindowLongPtrW(vw->hwnd, GWL_EXSTYLE, (LONG_PTR)vw->saved_exstyle);
        if (vw->saved_wp.length == sizeof(vw->saved_wp)) {
            (void)SetWindowPlacement(vw->hwnd, &vw->saved_wp);
        }
        SetWindowPos(
            vw->hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        rs_viewer_layout_toolbar(vw);
        rs_viewer_sync_kbd_hook(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    rs_tb_sync_tooltips(vw);
}

static void rs_viewer_close_to_list_ex(rs_viewer_win_t *vw, bool show_list) {
    if (vw == nullptr) return;
    if (vw->modal_depth > 0) {
        if (!vw->close_pending) {
            vw->close_pending = true;
            vw->close_show_list = show_list;
        } else {
            vw->close_show_list = vw->close_show_list && show_list;
        }
        return;
    }
    if (vw->disconnecting) return;
    vw->disconnecting = true;
    KillTimer(vw->hwnd, IDT_TB_AUTOHIDE);
    KillTimer(vw->hwnd, IDT_AUTO_RESIZE);
    if (vw->clip_listening && vw->hwnd != nullptr) {
        (void)RemoveClipboardFormatListener(vw->hwnd);
        vw->clip_listening = false;
    }
    rs_win_info_close();
    rs_viewer_release_capture(vw);
    rs_viewer_sync_kbd_hook(vw);
    if (vw->sess != nullptr) {
        rs_win_session_stop(vw->sess);
        vw->sess = nullptr;
    }
    if (vw->guest_cursor != nullptr) {
        DestroyIcon(vw->guest_cursor);
        vw->guest_cursor = nullptr;
    }
    if (vw->tb_tooltip != nullptr) {
        DestroyWindow(vw->tb_tooltip);
        vw->tb_tooltip = nullptr;
    }
    if (vw->tb_slit != nullptr) {
        (void)slit_gui_detach(vw->tb_slit);
        vw->tb_slit = nullptr;
    }
    rs_win_app_t *app = vw->app;
    if (vw->tb_hwnd != nullptr) {
        SetWindowLongPtrW(vw->tb_hwnd, GWLP_USERDATA, 0);
    }
    if (vw->hwnd != nullptr) {
        SetWindowLongPtrW(vw->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(vw->hwnd);
        vw->hwnd = nullptr;
    }
    if (app != nullptr && app->viewer == vw) {
        app->viewer = nullptr;
    }
    if (app != nullptr) {
        app->alloc.free_fn(app->alloc.ctx, vw);
        if (show_list && app->conn_win != nullptr) {
            (void)slit_gui_show(app->conn_win);
            (void)slit_gui_invalidate(app->conn_win);
        }
    }
}

static void rs_viewer_close_to_list(rs_viewer_win_t *vw) {
    rs_viewer_close_to_list_ex(vw, true);
}

static void rs_viewer_modal_enter(rs_viewer_win_t *vw) {
    if (vw != nullptr) ++vw->modal_depth;
}

static bool rs_viewer_modal_leave(rs_viewer_win_t *vw) {
    if (vw == nullptr) return false;
    if (vw->modal_depth > 0) --vw->modal_depth;
    if (vw->modal_depth == 0 && vw->close_pending) {
        bool show = vw->close_show_list;
        vw->close_pending = false;
        rs_viewer_close_to_list_ex(vw, show);
        return false;
    }
    return !vw->disconnecting;
}

static bool rs_resolve_downloads_dir(const rs_win_app_t *app, wchar_t *out_dir, size_t cap) {
    if (out_dir == nullptr || cap < 16u) return false;
    out_dir[0] = L'\0';
    if (app != nullptr && app->settings.download_dir[0] != '\0') {
        rs_utf8_to_wide(app->settings.download_dir, out_dir, cap);
    } else {
        wchar_t exe_w[512] = { 0 };
        DWORD en = GetModuleFileNameW(nullptr, exe_w, 512u);
        if (en > 0u && en < 512u) {
            wchar_t *sl = wcsrchr(exe_w, L'\\');
            if (sl == nullptr) sl = wcsrchr(exe_w, L'/');
            if (sl != nullptr) *(sl + 1) = L'\0';
            int sn = _snwprintf(out_dir, cap, L"%lsdownloads", exe_w);
            if (sn <= 0 || (size_t)sn >= cap) out_dir[0] = L'\0';
        }
        if (out_dir[0] == L'\0') {
            (void)rs_build_localappdata_path(L"downloads", out_dir, cap);
        }
    }
    if (out_dir[0] == L'\0') return false;
    if (!CreateDirectoryW(out_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

static bool rs_viewer_do_upload(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return false;
    if (!vw->app->settings.file_xfer_enabled) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload unavailable: file transfer is disabled in Settings");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }
    if (!rs_win_session_is_vdagent_connected(vw->sess)) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload unavailable: guest vdagent is not connected");
        rs_win_log_show(vw->app->hinst, nullptr);
        return true;
    }
    wchar_t path_buf[1024] = { 0 };
    OPENFILENAMEW ofn = {
        .lStructSize = sizeof(ofn),
        .hwndOwner = vw->hwnd,
        .lpstrFilter = L"All Files (*.*)\0*.*\0",
        .lpstrFile = path_buf,
        .nMaxFile = 1024,
        .lpstrTitle = L"Upload File to Remote Guest (SPICE vdagent)",
        .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
    };
    rs_viewer_modal_enter(vw);
    BOOL picked = GetOpenFileNameW(&ofn);
    if (!rs_viewer_modal_leave(vw)) return false;
    if (picked && vw->sess != nullptr) {
        if (rs_win_session_upload_file(vw->sess, path_buf)) {
            rs_win_log_show(vw->app->hinst, nullptr);
        }
    }
    return true;
}

static bool rs_viewer_do_download_browse(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return false;
    wchar_t dl_dir[512] = { 0 };
    if (!rs_resolve_downloads_dir(vw->app, dl_dir, 512u)) {
        rs_win_log_append_utf8("ERROR", "[Xfer] Cannot resolve downloads directory");
        return true;
    }

    wchar_t path_buf[1024] = { 0 };
    OPENFILENAMEW ofn = {
        .lStructSize = sizeof(ofn),
        .hwndOwner = vw->hwnd,
        .lpstrFilter = L"All Files (*.*)\0*.*\0",
        .lpstrFile = path_buf,
        .nMaxFile = 1024,
        .lpstrInitialDir = dl_dir,
        .lpstrTitle = L"Downloaded Files (select file to reveal in Explorer)",
        .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NODEREFERENCELINKS,
    };
    rs_viewer_modal_enter(vw);
    BOOL picked = GetOpenFileNameW(&ofn);
    if (!rs_viewer_modal_leave(vw)) return false;
    if (picked) {
        PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path_buf);
        if (pidl != nullptr) {
            (void)SHOpenFolderAndSelectItems(pidl, 0u, nullptr, 0u);
            ILFree(pidl);
        } else {
            (void)ShellExecuteW(vw->hwnd, L"explore", dl_dir, nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    return true;
}

static void rs_viewer_apply_settings_change(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->app->settings.clipboard_mode != RS_CLIP_OFF) {
        vw->app->last_active_clip_mode = vw->app->settings.clipboard_mode;
    }
    if (vw->sess != nullptr) {
        rs_win_session_update_settings(vw->sess, &vw->app->settings);
    }
    vw->scale_mode = vw->app->settings.scale_mode;
    if (!vw->fullscreen) {
        vw->tb_pinned = vw->app->settings.toolbar_pinned;
        if (vw->tb_pinned) vw->tb_floating_vis = false;
        rs_viewer_layout_toolbar(vw);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    rs_tb_sync_tooltips(vw);
    InvalidateRect(vw->hwnd, nullptr, FALSE);
}

static bool rs_viewer_open_res_dialog(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return false;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    uint32_t gw = 0u, gh = 0u;
    if (vw->sess != nullptr) (void)rs_win_session_get_surface_size(vw->sess, &gw, &gh);

    rs_res_dlg_state_t st = {
        .guest_w = gw,
        .guest_h = gh,
        .client_w = cr.right - cr.left,
        .client_h = (cr.bottom - cr.top) - rs_viewer_top_inset(vw),
        .scale_mode = vw->scale_mode,
        .force_resolution = vw->app->settings.force_resolution,
        .forced_width = vw->app->settings.forced_width,
        .forced_height = vw->app->settings.forced_height,
        .fullscreen = vw->fullscreen,
        .action = RS_RES_ACT_APPLY,
    };
    rs_viewer_modal_enter(vw);
    bool accepted = rs_win_res_dialog(vw->app->hinst, vw->hwnd, &st);
    if (!rs_viewer_modal_leave(vw)) return false;
    if (!accepted) return true;

    bool fs_changed = (st.fullscreen != vw->fullscreen);
    vw->scale_mode = st.scale_mode;
    vw->app->settings.scale_mode = st.scale_mode;
    vw->app->settings.force_resolution = st.force_resolution;
    vw->app->settings.forced_width = st.forced_width;
    vw->app->settings.forced_height = st.forced_height;
    (void)rs_save_config_to_disk(vw->app);

    if (vw->sess != nullptr) {
        rs_win_session_update_settings(vw->sess, &vw->app->settings);
        if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution &&
            st.client_w >= (int)RS_FORCED_W_MIN && st.client_h >= (int)RS_FORCED_H_MIN) {
            rs_win_session_send_monitors_config(
                vw->sess, (uint32_t)st.client_w, (uint32_t)st.client_h);
        }
    }
    if (fs_changed) {
        rs_viewer_set_fullscreen(vw, st.fullscreen);
    }
    rs_viewer_sync_scrollbars(vw);
    rs_viewer_sync_info_ctx(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    InvalidateRect(vw->hwnd, nullptr, FALSE);

    switch (st.action) {
    case RS_RES_ACT_CAD:
        rs_viewer_send_ctrl_alt_del(vw);
        break;
    case RS_RES_ACT_INFO: {
        RECT cr2;
        GetClientRect(vw->hwnd, &cr2);
        rs_win_info_show(
            vw->app->hinst, vw->hwnd, vw->sess, &vw->app->settings,
            vw->scale_mode, cr2.right - cr2.left, cr2.bottom - cr2.top);
        break;
    }
    case RS_RES_ACT_MESSAGES:
        rs_win_log_show(vw->app->hinst, nullptr);
        break;
    case RS_RES_ACT_SETTINGS: {
        rs_viewer_modal_enter(vw);
        bool set_ok = rs_win_settings_dialog(vw->app->hinst, vw->hwnd, &vw->app->settings);
        if (!rs_viewer_modal_leave(vw)) return false;
        if (set_ok) {
            (void)rs_save_config_to_disk(vw->app);
            rs_viewer_apply_settings_change(vw);
        }
        break;
    }
    case RS_RES_ACT_APPLY:
    default:
        break;
    }
    return true;
}

static void rs_tb_put_item(
    slit_gui_win *w,
    int id,
    const wchar_t *label,
    int behaviour,
    int value,
    unsigned flags,
    int width_dip) {
    slit_gui_box b = {
        .id = id,
        .text = label,
        .len = -1,
        .behaviour = behaviour,
        .flags = flags,
        .value = value,
        .width = width_dip,
    };
    (void)slit_gui_put(w, &b);
}

static void rs_tb_describe(slit_gui_win *w, void *user) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;
    int dips[8];
    rs_tb_compute_geometry(vw, dips);

    bool vd_ok = rs_win_session_is_vdagent_connected(vw->sess);
    bool clip_on = vd_ok && (vw->app->settings.clipboard_mode != RS_CLIP_OFF);

    rs_tb_put_item(
        w, ID_TB_PIN, L"Pin", SLIT_GUI_B_TOGGLE,
        (!vw->fullscreen && vw->tb_pinned) ? 1 : 0,
        vw->fullscreen ? SLIT_GUI_DISABLED : 0u, dips[0]);
    rs_tb_put_item(
        w, ID_TB_FIT, L"Fit", SLIT_GUI_B_TOGGLE,
        (vw->scale_mode == RS_SCALE_FIT) ? 1 : 0, 0u, dips[1]);
    rs_tb_put_item(
        w, ID_TB_KEY, L"Key", SLIT_GUI_B_TOGGLE,
        vw->captured ? 1 : 0, 0u, dips[2]);
    rs_tb_put_item(
        w, ID_TB_CLIP, L"Clip.", SLIT_GUI_B_TOGGLE,
        clip_on ? 1 : 0, vd_ok ? 0u : SLIT_GUI_DISABLED, dips[3]);
    rs_tb_put_item(
        w, ID_TB_DISCONNECT, L"Disconnect", SLIT_GUI_B_PRESS,
        0, SLIT_GUI_CANCEL, dips[4]);
    rs_tb_put_item(
        w, ID_TB_RES, L"Res.", SLIT_GUI_B_PRESS,
        0, 0u, dips[5]);
    rs_tb_put_item(
        w, ID_TB_UP, L"Up", SLIT_GUI_B_PRESS,
        0, 0u, dips[6]);
    rs_tb_put_item(
        w, ID_TB_DN, L"Dn", SLIT_GUI_B_PRESS,
        0, 0u, dips[7]);
}

static bool rs_tb_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    (void)w;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;
    switch (e->id) {
    case ID_TB_PIN:
        if (!vw->fullscreen) {
            vw->tb_pinned = (e->value != 0);
            if (!vw->tb_pinned) vw->tb_floating_vis = true;
            rs_viewer_layout_toolbar(vw);
            rs_viewer_sync_scrollbars(vw);
            InvalidateRect(vw->hwnd, nullptr, FALSE);
        }
        SetFocus(vw->hwnd);
        return true;

    case ID_TB_FIT:
        vw->scale_mode = (e->value != 0) ? RS_SCALE_FIT : RS_SCALE_ONE_TO_ONE;
        rs_viewer_sync_scrollbars(vw);
        rs_viewer_sync_info_ctx(vw);
        InvalidateRect(vw->hwnd, nullptr, FALSE);
        SetFocus(vw->hwnd);
        return false;

    case ID_TB_KEY:
        rs_viewer_update_capture(vw, e->value != 0);
        if (!vw->captured) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_CLIP:
        if (rs_win_session_is_vdagent_connected(vw->sess)) {
            if (e->value != 0) {
                rs_clipboard_mode_t restore = vw->app->last_active_clip_mode;
                if (restore == RS_CLIP_OFF) restore = RS_CLIP_BIDIRECTIONAL;
                vw->app->settings.clipboard_mode = restore;
                rs_win_log_append_utf8("INFO", "[Clipboard] Sync enabled");
            } else {
                if (vw->app->settings.clipboard_mode != RS_CLIP_OFF) {
                    vw->app->last_active_clip_mode = vw->app->settings.clipboard_mode;
                }
                vw->app->settings.clipboard_mode = RS_CLIP_OFF;
                rs_win_log_append_utf8("INFO", "[Clipboard] Sync paused");
            }
            if (vw->sess != nullptr) {
                rs_win_session_update_settings(vw->sess, &vw->app->settings);
            }
            (void)rs_save_config_to_disk(vw->app);
            rs_tb_sync_tooltips(vw);
        }
        SetFocus(vw->hwnd);
        return true;

    case ID_TB_DISCONNECT:
        if (vw->hwnd != nullptr) {
            PostMessageW(vw->hwnd, WM_CLOSE, 0, 0);
        }
        return false;

    case ID_TB_RES:
        if (rs_viewer_open_res_dialog(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_UP:
        if (rs_viewer_do_upload(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    case ID_TB_DN:
        if (rs_viewer_do_download_browse(vw)) {
            SetFocus(vw->hwnd);
        }
        return false;

    default:
        return false;
    }
}

static LRESULT CALLBACK rs_tb_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (vw != nullptr && vw->tb_slit != nullptr) {
        if (msg == WM_MOUSEWHEEL) {
            vw->tb_wheel_acc += (short)HIWORD(wp);
            int notches = vw->tb_wheel_acc / WHEEL_DELTA;
            if (notches != 0) {
                vw->tb_wheel_acc -= notches * WHEEL_DELTA;
                /* Step strictly 1 wrapped row per wheel notch (SlitGUI PgUp/PgDn steps visible=1 line). */
                WPARAM vk = (notches > 0) ? VK_PRIOR : VK_NEXT;
                int steps = (notches > 0) ? notches : -notches;
                if (steps > 16) steps = 16;
                for (int i = 0; i < steps; ++i) {
                    LRESULT r = 0;
                    (void)slit_gui_handle_msg(vw->tb_slit, hwnd, WM_KEYDOWN, vk, 0, &r);
                }
                rs_tb_sync_tooltips(vw);
            }
            return 0;
        }
        LRESULT slit_res = 0;
        if (slit_gui_handle_msg(vw->tb_slit, hwnd, msg, wp, lp, &slit_res)) {
            return slit_res;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static uint8_t rs_vk_to_mouse_button(UINT msg, WPARAM wp) {
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: return RS_SPICE_MOUSE_BUTTON_LEFT;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: return RS_SPICE_MOUSE_BUTTON_MIDDLE;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: return RS_SPICE_MOUSE_BUTTON_RIGHT;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        return (HIWORD(wp) == XBUTTON1) ? RS_SPICE_MOUSE_BUTTON_SIDE : RS_SPICE_MOUSE_BUTTON_EXTRA;
    default:
        return RS_SPICE_MOUSE_BUTTON_INVALID;
    }
}

static void rs_viewer_forward_mouse_move(rs_viewer_win_t *vw, int cx, int cy) {
    if (vw->sess == nullptr) return;
    if (!vw->tb_pinned && cy >= 0 && cy <= 6) {
        if (!vw->tb_floating_vis) {
            vw->tb_floating_vis = true;
            rs_viewer_layout_toolbar(vw);
            SetTimer(vw->hwnd, IDT_TB_AUTOHIDE, 150u, nullptr);
        }
    }

    uint32_t gw = 0u, gh = 0u;
    if (!rs_win_session_get_surface_size(vw->sess, &gw, &gh)) return;

    if (rs_win_session_is_abs_mouse(vw->sess)) {
        RECT cr;
        GetClientRect(vw->hwnd, &cr);
        rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cr.right, cr.bottom, gw, gh);
        uint32_t gx = 0u, gy = 0u;
        if (rs_map_client_to_guest_viewport(cx, cy, &vp, gw, gh, &gx, &gy)) {
            rs_win_input_cmd_t cmd = {
                .kind = RS_INP_CMD_MOUSE_POS,
                .u1 = gx,
                .u2 = gy,
                .u8 = 0u,
            };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
    } else if (vw->captured) {
        if (vw->have_last_pt) {
            int dx = cx - vw->last_pt.x;
            int dy = cy - vw->last_pt.y;
            if (dx != 0 || dy != 0) {
                rs_win_input_cmd_t cmd = {
                    .kind = RS_INP_CMD_MOUSE_MOTION,
                    .dx = dx,
                    .dy = dy,
                };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        vw->last_pt = (POINT){ cx, cy };
        vw->have_last_pt = true;
    }
}

static void rs_viewer_handle_clipboard_update(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting || vw->clip_self_update) return;
    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if (cm != RS_CLIP_BIDIRECTIONAL && cm != RS_CLIP_HOST_TO_GUEST) return;
    DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0u && seq == vw->last_self_clip_seq) return;
    if (GetClipboardOwner() == vw->hwnd) return;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return;
    if (!OpenClipboard(vw->hwnd)) return;

    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata != nullptr) {
        SIZE_T raw_bytes = GlobalSize(hdata);
        size_t max_w = raw_bytes / sizeof(wchar_t);
        const wchar_t *ws = (const wchar_t *)GlobalLock(hdata);
        if (ws != nullptr && max_w > 0u) {
            size_t wlen = wcsnlen(ws, max_w);
            if (wlen > 0u && wlen <= (size_t)INT_MAX) {
                int need = WideCharToMultiByte(CP_UTF8, 0, ws, (int)wlen, nullptr, 0, nullptr, nullptr);
                if (need > 0 && need <= 2 * 1024 * 1024) {
                    proven_result_mem_mut_t buf = vw->app->alloc.alloc_fn(vw->app->alloc.ctx, (size_t)need, 1u);
                    if (proven_is_ok(buf.err)) {
                        int n = WideCharToMultiByte(
                            CP_UTF8, 0, ws, (int)wlen, (char *)buf.value.ptr, need, nullptr, nullptr);
                        if (n > 0) {
                            rs_win_session_set_host_clipboard_utf8(
                                vw->sess, (const char *)buf.value.ptr, (size_t)n);
                        }
                        SecureZeroMemory(buf.value.ptr, (size_t)need);
                        vw->app->alloc.free_fn(vw->app->alloc.ctx, buf.value.ptr);
                    }
                }
            }
        }
        if (ws != nullptr) GlobalUnlock(hdata);
    }
    CloseClipboard();
}

static void rs_viewer_apply_guest_clipboard(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return;
    char *utf8 = nullptr;
    size_t len = 0u;
    if (!rs_win_session_take_guest_clipboard_utf8(vw->sess, &utf8, &len)) return;

    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if ((cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST) &&
        len > 0u && len <= (size_t)INT_MAX) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, nullptr, 0);
        if (wlen > 0 && OpenClipboard(vw->hwnd)) {
            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)wlen + 1u) * sizeof(wchar_t));
            if (hg != nullptr) {
                wchar_t *dst = (wchar_t *)GlobalLock(hg);
                if (dst != nullptr) {
                    int conv = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, dst, wlen);
                    if (conv > 0) {
                        dst[conv] = L'\0';
                        GlobalUnlock(hg);
                        vw->clip_self_update = true;
                        EmptyClipboard();
                        if (SetClipboardData(CF_UNICODETEXT, hg) != nullptr) {
                            hg = nullptr;
                            vw->last_self_clip_seq = GetClipboardSequenceNumber();
                        }
                        vw->clip_self_update = false;
                    } else {
                        GlobalUnlock(hg);
                    }
                }
                if (hg != nullptr) GlobalFree(hg);
            }
            CloseClipboard();
        }
    }
    if (len > 0u) SecureZeroMemory(utf8, len);
    rs_win_session_free_buf(vw->sess, utf8);
}

static LRESULT CALLBACK rs_viewer_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        vw = (rs_viewer_win_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        return 0;
    }
    if (vw == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_DESTROY) {
        if (!vw->disconnecting) {
            KillTimer(hwnd, IDT_TB_AUTOHIDE);
            KillTimer(hwnd, IDT_AUTO_RESIZE);
            if (vw->clip_listening) {
                (void)RemoveClipboardFormatListener(hwnd);
                vw->clip_listening = false;
            }
            rs_win_info_close();
            if (vw->captured) {
                vw->captured = false;
                ClipCursor(nullptr);
            }
            if (vw->kbd_hook != nullptr) {
                UnhookWindowsHookEx(vw->kbd_hook);
                vw->kbd_hook = nullptr;
                if (g_hook_viewer == vw) g_hook_viewer = nullptr;
            }
            if (vw->sess != nullptr) {
                rs_win_session_stop(vw->sess);
                vw->sess = nullptr;
            }
        }
        return 0;
    }
    if (vw->disconnecting) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_SYSCOMMAND: {
        UINT sc = (UINT)(wp & 0xFFF0u);
        switch (sc) {
        case ID_SYS_INFO: {
            RECT cr;
            GetClientRect(hwnd, &cr);
            rs_win_info_show(
                vw->app->hinst, hwnd, vw->sess, &vw->app->settings,
                vw->scale_mode, cr.right - cr.left, cr.bottom - cr.top);
            return 0;
        }
        case ID_SYS_MESSAGES:
            rs_win_log_show(vw->app->hinst, nullptr);
            return 0;
        case ID_SYS_SETTINGS: {
            rs_viewer_modal_enter(vw);
            bool ok = rs_win_settings_dialog(vw->app->hinst, hwnd, &vw->app->settings);
            if (!rs_viewer_modal_leave(vw)) return 0;
            if (ok) {
                (void)rs_save_config_to_disk(vw->app);
                rs_viewer_apply_settings_change(vw);
            }
            return 0;
        }
        case ID_SYS_FULLSCREEN:
            rs_viewer_set_fullscreen(vw, !vw->fullscreen);
            return 0;
        case ID_SYS_CAD:
            rs_viewer_send_ctrl_alt_del(vw);
            return 0;
        case ID_SYS_CANCEL_XFER:
            if (vw->sess != nullptr) rs_win_session_cancel_xfers(vw->sess);
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_SIZE:
        rs_viewer_layout_toolbar(vw);
        rs_viewer_sync_scrollbars(vw);
        rs_viewer_sync_info_ctx(vw);
        if (wp == SIZE_MINIMIZED) {
            rs_viewer_release_capture(vw);
        } else if (vw->captured) {
            rs_viewer_update_capture(vw, true);
        }
        if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution) {
            SetTimer(hwnd, IDT_AUTO_RESIZE, 300u, nullptr);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOVE:
    case WM_DISPLAYCHANGE:
        if (vw->captured && !IsIconic(hwnd)) {
            rs_viewer_update_capture(vw, true);
        }
        break;

    case WM_ENTERMENULOOP:
    case WM_CANCELMODE:
        rs_viewer_release_capture(vw);
        break;

    case WM_HSCROLL:
    case WM_VSCROLL: {
        bool horiz = (msg == WM_HSCROLL);
        SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_ALL };
        if (GetScrollInfo(hwnd, horiz ? SB_HORZ : SB_VERT, &si)) {
            int pos = si.nPos;
            int step = 32;
            switch (LOWORD(wp)) {
            case SB_LINELEFT:      pos -= step; break;
            case SB_LINERIGHT:     pos += step; break;
            case SB_PAGELEFT:      pos -= (int)si.nPage; break;
            case SB_PAGERIGHT:     pos += (int)si.nPage; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: pos = si.nTrackPos; break;
            default: break;
            }
            int max_pos = si.nMax - (int)si.nPage + 1;
            if (max_pos < 0) max_pos = 0;
            if (pos < 0) pos = 0;
            if (pos > max_pos) pos = max_pos;
            if (horiz) vw->scroll_x = pos;
            else vw->scroll_y = pos;
            si.fMask = SIF_POS;
            si.nPos = pos;
            SetScrollInfo(hwnd, horiz ? SB_HORZ : SB_VERT, &si, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT cr;
        GetClientRect(hwnd, &cr);
        int cw = cr.right - cr.left;
        int ch = cr.bottom - cr.top;
        HBRUSH bg = CreateSolidBrush(RGB(18, 20, 24));
        if (bg != nullptr) {
            wchar_t s_msg[384] = L"Waiting for guest display...";
            rs_win_session_phase_t ph = RS_SESS_CONNECTING;
            if (vw->sess != nullptr) {
                ph = rs_win_session_get_status(vw->sess, s_msg, 384u);
            }
            uint32_t gw = 0u, gh = 0u;
            if (vw->sess != nullptr && ph != RS_SESS_ERROR &&
                rs_win_session_has_frame(vw->sess) &&
                rs_win_session_get_surface_size(vw->sess, &gw, &gh)) {
                rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cw, ch, gw, gh);
                RECT dst = { vp.dst_rect.left, vp.dst_rect.top, vp.dst_rect.right, vp.dst_rect.bottom };
                RECT src = { vp.src_rect.left, vp.src_rect.top, vp.src_rect.right, vp.src_rect.bottom };
                RECT r_top = { 0, 0, cw, dst.top };
                RECT r_bot = { 0, dst.bottom, cw, ch };
                RECT r_l = { 0, dst.top, dst.left, dst.bottom };
                RECT r_r = { dst.right, dst.top, cw, dst.bottom };
                if (r_top.bottom > r_top.top) FillRect(hdc, &r_top, bg);
                if (r_bot.bottom > r_bot.top) FillRect(hdc, &r_bot, bg);
                if (r_l.right > r_l.left) FillRect(hdc, &r_l, bg);
                if (r_r.right > r_r.left) FillRect(hdc, &r_r, bg);
                (void)rs_win_session_paint_surface_ex(vw->sess, hdc, src, dst, vp.crisp_nearest);
            } else {
                FillRect(hdc, &cr, bg);
                int top_pad = rs_viewer_top_inset(vw);
                RECT tr = { 24, top_pad, cw - 24, ch };
                if (tr.right > tr.left && tr.bottom > tr.top) {
                    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                    HGDIOBJ old_f = SelectObject(hdc, font);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, RGB(230, 232, 238));
                    wchar_t full_msg[512];
                    if (ph == RS_SESS_ERROR) {
                        _snwprintf(full_msg, 512u,
                                   L"%ls\r\n\r\nSee the Messages & Log window for details.",
                                   s_msg);
                    } else {
                        _snwprintf(full_msg, 512u, L"%ls", s_msg);
                    }
                    full_msg[511] = L'\0';
                    RECT calc = tr;
                    int th = DrawTextW(hdc, full_msg, -1, &calc, DT_CALCRECT | DT_CENTER | DT_WORDBREAK);
                    RECT draw_r = tr;
                    int avail = tr.bottom - tr.top;
                    if (th < avail) {
                        draw_r.top = tr.top + (avail - th) / 2;
                    }
                    DrawTextW(hdc, full_msg, -1, &draw_r, DT_CENTER | DT_WORDBREAK);
                    SelectObject(hdc, old_f);
                }
            }
            DeleteObject(bg);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_APP_FRAME_READY: {
        uint32_t gw = 0u, gh = 0u;
        if (vw->sess != nullptr && rs_win_session_get_surface_size(vw->sess, &gw, &gh)) {
            if (gw != vw->last_gw || gh != vw->last_gh) {
                vw->last_gw = gw;
                vw->last_gh = gh;
                rs_viewer_update_title(vw);
                rs_viewer_sync_scrollbars(vw);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_TOGGLE_CAPTURE:
        rs_viewer_update_capture(vw, !vw->captured);
        if (!vw->captured && vw->fullscreen) {
            vw->tb_floating_vis = true;
            rs_viewer_layout_toolbar(vw);
            SetTimer(vw->hwnd, IDT_TB_AUTOHIDE, 150u, nullptr);
        }
        return 0;

    case WM_APP_TOGGLE_FULLSCREEN:
        rs_viewer_set_fullscreen(vw, !vw->fullscreen);
        return 0;

    case WM_APP_SEND_CAD:
        rs_viewer_send_ctrl_alt_del(vw);
        return 0;

    case WM_APP_CURSOR_READY:
        if (vw->sess != nullptr &&
            rs_win_session_sync_cursor(vw->sess, &vw->cursor_gen, &vw->guest_cursor, &vw->cursor_visible)) {
            POINT pt;
            if (GetCursorPos(&pt) && WindowFromPoint(pt) == hwnd) {
                SendMessageW(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            }
        }
        return 0;

    case WM_APP_SESSION_STATE:
        if ((rs_win_session_phase_t)wp == RS_SESS_ERROR &&
            vw->app->settings.log_auto_open_on_error && !vw->error_log_opened) {
            vw->error_log_opened = true;
            rs_win_log_show(vw->app->hinst, nullptr);
        }
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
        rs_tb_sync_tooltips(vw);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_CLIPBOARD_DATA:
        rs_viewer_apply_guest_clipboard(vw);
        return 0;

    case WM_APP_XFER_UPDATE:
        return 0;

    case WM_APP_XFER_ASK: {
        rs_win_dl_prompt_t pr = { 0 };
        if (vw->sess != nullptr && rs_win_session_peek_download_prompt(vw->sess, &pr)) {
            wchar_t wname[RS_PROFILE_CA_CAP] = { 0 };
            rs_utf8_to_wide(pr.filename, wname, RS_PROFILE_CA_CAP);
            wchar_t text[512] = { 0 };
            _snwprintf(
                text, 512u,
                L"The remote guest wants to send a file to this computer:\r\n\r\n"
                L"  File: %ls\r\n"
                L"  Size: %llu bytes\r\n\r\n"
                L"Accept and save to your Downloads folder?",
                wname, (unsigned long long)pr.bytes_total);
            text[511] = L'\0';
            rs_viewer_modal_enter(vw);
            int ans = MessageBoxW(
                hwnd, text, L"RubraSpice \u2014 Incoming Guest File",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
            bool still_alive = rs_viewer_modal_leave(vw);
            if (!still_alive) return 0;
            if (vw->sess != nullptr) {
                rs_win_session_respond_download_prompt(vw->sess, pr.id, ans == IDYES);
            }
        }
        return 0;
    }

    case WM_CLIPBOARDUPDATE:
        rs_viewer_handle_clipboard_update(vw);
        return 0;

    case WM_DROPFILES: {
        HDROP hd = (HDROP)wp;
        UINT cnt = DragQueryFileW(hd, 0xFFFFFFFFu, nullptr, 0u);
        for (UINT i = 0u; i < cnt; ++i) {
            wchar_t path[1024] = { 0 };
            if (DragQueryFileW(hd, i, path, 1024u) > 0u) {
                DWORD attrs = GetFileAttributesW(path);
                if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                    (void)rs_win_session_upload_file(vw->sess, path);
                }
            }
        }
        DragFinish(hd);
        return 0;
    }

    case WM_TIMER:
        if (wp == IDT_TB_AUTOHIDE && !vw->tb_pinned && vw->tb_floating_vis && vw->tb_slit != nullptr) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                RECT cr;
                GetClientRect(hwnd, &cr);
                int tb_h = slit_gui_px(vw->tb_slit, 34);
                if (pt.x < 0 || pt.x > cr.right || pt.y < 0 || pt.y > tb_h + 16) {
                    vw->tb_floating_vis = false;
                    rs_viewer_layout_toolbar(vw);
                    KillTimer(hwnd, IDT_TB_AUTOHIDE);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        } else if (wp == IDT_AUTO_RESIZE) {
            KillTimer(hwnd, IDT_AUTO_RESIZE);
            if (vw->scale_mode == RS_SCALE_AUTO_RESIZE && !vw->app->settings.force_resolution &&
                vw->sess != nullptr) {
                RECT cr;
                GetClientRect(hwnd, &cr);
                int cw = cr.right - cr.left;
                int ch = (cr.bottom - cr.top) - rs_viewer_top_inset(vw);
                if (cw >= (int)RS_FORCED_W_MIN && ch >= (int)RS_FORCED_H_MIN) {
                    uint32_t gw = 0u, gh = 0u;
                    if (!rs_win_session_get_surface_size(vw->sess, &gw, &gh) ||
                        gw != (uint32_t)cw || gh != (uint32_t)ch) {
                        rs_win_session_send_monitors_config(vw->sess, (uint32_t)cw, (uint32_t)ch);
                    }
                }
            }
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && vw->sess != nullptr) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                uint32_t gw = 0u, gh = 0u;
                if (rs_win_session_get_surface_size(vw->sess, &gw, &gh)) {
                    RECT cr;
                    GetClientRect(hwnd, &cr);
                    rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cr.right, cr.bottom, gw, gh);
                    if (pt.x >= vp.dst_rect.left && pt.x < vp.dst_rect.right &&
                        pt.y >= vp.dst_rect.top && pt.y < vp.dst_rect.bottom) {
                        if (!vw->cursor_visible) {
                            SetCursor(nullptr);
                        } else if (vw->guest_cursor != nullptr) {
                            SetCursor(vw->guest_cursor);
                        } else {
                            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                        }
                        return TRUE;
                    }
                }
            }
        }
        break;

    case WM_MOUSEMOVE:
        rs_viewer_forward_mouse_move(vw, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
        return 0;

    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        SetFocus(hwnd);
        int cx = (int)(short)LOWORD(lp);
        int cy = (int)(short)HIWORD(lp);
        rs_viewer_forward_mouse_move(vw, cx, cy);
        uint8_t btn = rs_vk_to_mouse_button(msg, wp);
        if (vw->sess != nullptr && btn != RS_SPICE_MOUSE_BUTTON_INVALID) {
            rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_MOUSE_PRESS, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
    case WM_XBUTTONUP: {
        uint8_t btn = rs_vk_to_mouse_button(msg, wp);
        if (vw->sess != nullptr && btn != RS_SPICE_MOUSE_BUTTON_INVALID) {
            rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (vw->sess != nullptr && delta != 0) {
            uint8_t btn = (delta > 0) ? RS_SPICE_MOUSE_BUTTON_UP : RS_SPICE_MOUSE_BUTTON_DOWN;
            rs_win_input_cmd_t pcmd = { .kind = RS_INP_CMD_MOUSE_PRESS, .u8 = btn };
            rs_win_input_cmd_t rcmd = { .kind = RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
            rs_win_session_enqueue_input(vw->sess, &pcmd);
            rs_win_session_enqueue_input(vw->sess, &rcmd);
        }
        return 0;
    }

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (ctrl && alt) {
            if (wp == VK_F12) {
                rs_viewer_update_capture(vw, !vw->captured);
                return 0;
            }
            if (wp == VK_RETURN) {
                rs_viewer_set_fullscreen(vw, !vw->fullscreen);
                return 0;
            }
            if (wp == VK_END || wp == VK_INSERT) {
                rs_viewer_send_ctrl_alt_del(vw);
                return 0;
            }
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_F4 && !vw->captured && !vw->fullscreen) {
            break; /* Allow normal Alt+F4 close when uncaptured in windowed mode */
        }
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_DOWN, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_KEYUP:
    case WM_SYSKEYUP: {
        if (msg == WM_SYSKEYUP && wp == VK_F4 && !vw->captured && !vw->fullscreen) break;
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_UP, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_SETFOCUS:
        rs_viewer_sync_kbd_hook(vw);
        return 0;

    case WM_KILLFOCUS:
        /* Ignore focus moving to our own child toolbar so Fit/Key/Clip/Pin clicks don't drop Passthrough Input. */
        if ((HWND)wp != vw->tb_hwnd) {
            rs_viewer_release_capture(vw);
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            rs_viewer_release_capture(vw);
        } else {
            rs_viewer_sync_kbd_hook(vw);
        }
        break;

    case WM_CLOSE:
        rs_viewer_close_to_list(vw);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool rs_win_viewer_open(
    rs_win_app_t *app,
    const rs_profile_t *prof,
    proven_u8str_view_t password_utf8) {
    if (app == nullptr || prof == nullptr || app->viewer != nullptr) return false;
    static bool cls_reg = false;
    static const wchar_t k_vcls[] = L"RubraSpiceViewer";
    static const wchar_t k_tcls[] = L"RubraSpiceToolbar";
    if (!cls_reg) {
        WNDCLASSEXW vwc = {
            .cbSize = sizeof(vwc),
            .lpfnWndProc = rs_viewer_wndproc,
            .hInstance = app->hinst,
            .hIcon = (HICON)LoadImageW(
                app->hinst, MAKEINTRESOURCEW(RS_IDI_APP_ICON), IMAGE_ICON,
                GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                LR_DEFAULTCOLOR | LR_SHARED),
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_vcls,
            .hIconSm = (HICON)LoadImageW(
                app->hinst, MAKEINTRESOURCEW(RS_IDI_APP_ICON), IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                LR_DEFAULTCOLOR | LR_SHARED),
        };
        if (RegisterClassExW(&vwc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        WNDCLASSW twc = {
            .lpfnWndProc = rs_tb_wndproc,
            .hInstance = app->hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_tcls,
        };
        if (RegisterClassW(&twc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        cls_reg = true;
    }

    proven_result_mem_mut_t vm = app->alloc.alloc_fn(app->alloc.ctx, sizeof(rs_viewer_win_t), 8u);
    if (!proven_is_ok(vm.err)) return false;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)vm.value.ptr;
    memset(vw, 0, sizeof(*vw));
    vw->app = app;
    vw->tb_pinned = app->settings.toolbar_pinned;
    vw->scale_mode = app->settings.scale_mode;
    vw->cursor_visible = true;
    rs_utf8_to_wide(prof->name, vw->prof_name, RS_PROFILE_NAME_CAP);

    int vx = CW_USEDEFAULT, vy = CW_USEDEFAULT, vw_w = 1040, vw_h = 680;
    RECT wa = { 0 };
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        int aw = wa.right - wa.left;
        int ah = wa.bottom - wa.top;
        if (vw_w > aw - 40) vw_w = aw - 40;
        if (vw_h > ah - 40) vw_h = ah - 40;
        vx = wa.left + (aw - vw_w) / 2;
        vy = wa.top + (ah - vw_h) / 2;
    }

    vw->hwnd = CreateWindowExW(
        0, k_vcls, L"RubraSpice", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        vx, vy, vw_w, vw_h,
        nullptr, nullptr, app->hinst, vw);
    if (vw->hwnd == nullptr) {
        app->alloc.free_fn(app->alloc.ctx, vw);
        return false;
    }
    rs_viewer_update_title(vw);

    HMENU sys_menu = GetSystemMenu(vw->hwnd, FALSE);
    if (sys_menu != nullptr) {
        AppendMenuW(sys_menu, MF_SEPARATOR, 0u, nullptr);
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_INFO, L"Session Info...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_MESSAGES, L"Messages & Log...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_SETTINGS, L"Global Settings...");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_FULLSCREEN, L"Toggle Fullscreen (Ctrl+Alt+Enter)");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_CAD, L"Send Ctrl+Alt+Del");
        AppendMenuW(sys_menu, MF_STRING, ID_SYS_CANCEL_XFER, L"Cancel Active Transfer");
    }

    DragAcceptFiles(vw->hwnd, TRUE);
    vw->clip_listening = (AddClipboardFormatListener(vw->hwnd) != FALSE);

    vw->tb_hwnd = CreateWindowExW(
        0, k_tcls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, vw_w, 34, vw->hwnd, nullptr, app->hinst, nullptr);
    if (vw->tb_hwnd != nullptr) {
        SetWindowLongPtrW(vw->tb_hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        slit_gui_desc tbd = {
            .kind = SLIT_GUI_CHILD,
            .describe = rs_tb_describe,
            .on_event = rs_tb_on_event,
            .user = vw,
            .owner = vw->hwnd,
            .flags = SLIT_GUI_COMPACT | SLIT_GUI_UNICODE_GLYPHS,
            .font_dip = 11,
            .edit_lines = 0,
        };
        (void)slit_gui_attach(vw->tb_hwnd, &tbd, &vw->tb_slit);

        vw->tb_tooltip = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            vw->hwnd, nullptr, app->hinst, nullptr);
        if (vw->tb_tooltip != nullptr) {
            SendMessageW(vw->tb_tooltip, TTM_SETMAXTIPWIDTH, 0, 380);
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 300);
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 25000);
            SendMessageW(vw->tb_tooltip, TTM_SETDELAYTIME, TTDT_RESHOW, 100);
            int dips[8];
            rs_tb_compute_geometry(vw, dips);

            TOOLINFOW ti_key = {
                .cbSize = sizeof(ti_key),
                .uFlags = TTF_SUBCLASS,
                .hwnd = vw->tb_hwnd,
                .uId = (UINT_PTR)ID_TB_KEY,
                .rect = vw->tb_key_rect,
                .lpszText = (LPWSTR)k_key_tooltip,
            };
            SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti_key);

            TOOLINFOW ti_clip = {
                .cbSize = sizeof(ti_clip),
                .uFlags = TTF_SUBCLASS,
                .hwnd = vw->tb_hwnd,
                .uId = (UINT_PTR)ID_TB_CLIP,
                .rect = vw->tb_clip_rect,
                .lpszText = vw->tb_clip_tip,
            };
            SendMessageW(vw->tb_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti_clip);
        }
    }

    if (!proven_is_ok(rs_win_session_start(
            vw->hwnd, prof, password_utf8, !prof->use_tls, &app->settings, &vw->sess))) {
        rs_viewer_close_to_list(vw);
        return false;
    }

    app->viewer = vw;
    rs_viewer_layout_toolbar(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    ShowWindow(vw->hwnd, SW_SHOW);
    UpdateWindow(vw->hwnd);
    if (app->settings.capture_on_connect) {
        rs_viewer_update_capture(vw, true);
    }
    return true;
}

/* ---- SlitGUI Connection List Panel ---- */
static void rs_conn_describe(slit_gui_win *w, void *user) {
    rs_win_app_t *app = (rs_win_app_t *)user;
    (void)slit_gui_text(w, L"Saved Connections", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);

    if (app->profiles.count == 0u) {
        (void)slit_gui_text(w, L"(no saved connections yet \u2014 enter details below)", SLIT_GUI_MUTED);
        (void)slit_gui_break(w);
    } else {
        for (size_t i = 0u; i < app->profiles.count; ++i) {
            const rs_profile_t *p = &app->profiles.items[i];
            wchar_t wname[RS_PROFILE_NAME_CAP];
            wchar_t whost[RS_PROFILE_HOST_CAP];
            rs_utf8_to_wide(p->name, wname, RS_PROFILE_NAME_CAP);
            rs_utf8_to_wide(p->host, whost, RS_PROFILE_HOST_CAP);
            wchar_t row[256];
            _snwprintf(row, 256u, L"%ls  (%ls:%u, %ls)",
                       wname, whost, (unsigned)p->port, p->use_tls ? L"TLS" : L"Plain");
            row[255] = L'\0';
            slit_gui_box b = {
                .id = ID_CONN_ROW_BASE,
                .index = (int)i,
                .text = row,
                .len = -1,
                .behaviour = SLIT_GUI_B_PICK,
                .form = SLIT_GUI_RADIO,
                .group = 1,
                .value = ((int)i == app->selected_idx),
            };
            (void)slit_gui_put(w, &b);
            (void)slit_gui_break(w);
        }
    }

    (void)slit_gui_break(w);
    (void)slit_gui_text(w, L"Profile Details", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);

    slit_gui_box lbl_name = { .text = L"Name:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_name);
    slit_gui_box ed_name = {
        .id = ID_CONN_EDIT_NAME, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_name, .cap = (int)RS_PROFILE_NAME_CAP, .width = 220,
    };
    (void)slit_gui_put(w, &ed_name);
    (void)slit_gui_break(w);

    slit_gui_box lbl_host = { .text = L"Host:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_host);
    slit_gui_box ed_host = {
        .id = ID_CONN_EDIT_HOST, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_host, .cap = (int)RS_PROFILE_HOST_CAP, .width = 220,
    };
    (void)slit_gui_put(w, &ed_host);

    slit_gui_box lbl_port = { .text = L"Port:", .len = -1, .style = SLIT_GUI_MUTED, .width = 42 };
    (void)slit_gui_put(w, &lbl_port);
    slit_gui_box ed_port = {
        .id = ID_CONN_EDIT_PORT, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_port, .cap = 16, .width = 72,
    };
    (void)slit_gui_put(w, &ed_port);
    (void)slit_gui_break(w);

    slit_gui_box lbl_ca = { .text = L"CA PEM:", .len = -1, .style = SLIT_GUI_MUTED, .width = 64 };
    (void)slit_gui_put(w, &lbl_ca);
    slit_gui_box ed_ca = {
        .id = ID_CONN_EDIT_CA, .behaviour = SLIT_GUI_B_EDIT,
        .buf = app->edit_ca, .cap = (int)RS_PROFILE_CA_CAP, .width = 260,
    };
    (void)slit_gui_put(w, &ed_ca);
    (void)slit_gui_button(w, ID_CONN_BTN_BROWSE, L"Browse...", 0u);
    (void)slit_gui_break(w);

    (void)slit_gui_check(w, ID_CONN_CHK_TLS, L"Verify TLS (uncheck for plaintext)", app->edit_tls);
    (void)slit_gui_break(w);
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, ID_CONN_BTN_CONN, L"Connect", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, ID_CONN_BTN_SAVE, L"Save Profile", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_NEW, L"New", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DEL, L"Delete", SLIT_GUI_CANCEL);
    (void)slit_gui_button(w, ID_CONN_BTN_SETTINGS, L"Settings", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_LOG, L"Messages", 0u);
}

static bool rs_conn_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    rs_win_app_t *app = (rs_win_app_t *)user;
    switch (e->id) {
    case ID_CONN_ROW_BASE:
        if (e->index >= 0 && (size_t)e->index < app->profiles.count) {
            app->selected_idx = e->index;
            rs_load_editor_from_selected(app);
            (void)slit_gui_set_status(w, L"Selected profile");
            return true;
        }
        return false;

    case ID_CONN_CHK_TLS:
        app->edit_tls = (e->value != 0);
        return false;

    case ID_CONN_EDIT_NAME:
    case ID_CONN_EDIT_HOST:
    case ID_CONN_EDIT_PORT:
    case ID_CONN_EDIT_CA:
        return true;

    case ID_CONN_BTN_BROWSE: {
        wchar_t path_buf[RS_PROFILE_CA_CAP] = { 0 };
        wcsncpy(path_buf, app->edit_ca, RS_PROFILE_CA_CAP - 1u);
        OPENFILENAMEW ofn = {
            .lStructSize = sizeof(ofn),
            .hwndOwner = slit_gui_hwnd(w),
            .lpstrFilter = L"Certificate Files (*.pem;*.crt;*.cer)\0*.pem;*.crt;*.cer\0All Files (*.*)\0*.*\0",
            .lpstrFile = path_buf,
            .nMaxFile = (DWORD)RS_PROFILE_CA_CAP,
            .lpstrTitle = L"Select CA Certificate PEM File",
            .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
        };
        if (GetOpenFileNameW(&ofn)) {
            wcsncpy(app->edit_ca, path_buf, RS_PROFILE_CA_CAP - 1u);
            app->edit_ca[RS_PROFILE_CA_CAP - 1u] = L'\0';
            return true;
        }
        return false;
    }

    case ID_CONN_BTN_NEW:
        app->selected_idx = -1;
        rs_load_editor_from_selected(app);
        (void)slit_gui_set_status(w, L"New profile draft");
        return true;

    case ID_CONN_BTN_SAVE: {
        rs_profile_t p;
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Invalid profile (need Name, Host, Port 1..65535)");
            rs_win_log_append_utf8("WARN", "[Profile] Invalid profile fields (need Name, Host, Port 1..65535)");
            return false;
        }
        if (!proven_is_ok(rs_profile_list_add_or_update(&app->profiles, &p)) ||
            !rs_save_config_to_disk(app)) {
            (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
            return false;
        }
        const rs_profile_t *found = rs_profile_list_find(
            &app->profiles, proven_u8str_view_from_cstr(p.name));
        app->selected_idx = found ? (int)(found - app->profiles.items) : -1;
        (void)slit_gui_set_status(w, L"Saved to rubraspice.ini (passwords never saved)");
        return true;
    }

    case ID_CONN_BTN_DEL:
        if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
            proven_u8str_view_t nm = proven_u8str_view_from_cstr(
                app->profiles.items[app->selected_idx].name);
            (void)rs_profile_list_remove(&app->profiles, nm);
            (void)rs_save_config_to_disk(app);
            app->selected_idx = app->profiles.count > 0u ? 0 : -1;
            rs_load_editor_from_selected(app);
            (void)slit_gui_set_status(w, L"Deleted profile");
            return true;
        }
        return false;

    case ID_CONN_BTN_SETTINGS:
        if (rs_win_settings_dialog(app->hinst, slit_gui_hwnd(w), &app->settings)) {
            if (app->settings.clipboard_mode != RS_CLIP_OFF) {
                app->last_active_clip_mode = app->settings.clipboard_mode;
            }
            if (rs_save_config_to_disk(app)) {
                (void)slit_gui_set_status(w, L"Saved global settings to rubraspice.ini");
            } else {
                (void)slit_gui_set_status(w, L"Failed to save rubraspice.ini");
            }
            if (app->selected_idx < 0) {
                app->edit_tls = app->settings.default_tls;
                return true;
            }
        }
        return false;

    case ID_CONN_BTN_LOG:
        rs_win_log_show(app->hinst, nullptr);
        return false;

    case ID_CONN_BTN_CONN: {
        rs_profile_t p;
        if (app->edit_name[0] == L'\0' && app->edit_host[0] != L'\0') {
            wcsncpy(app->edit_name, app->edit_host, RS_PROFILE_NAME_CAP - 1u);
        }
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Enter valid Host and Port (1..65535)");
            rs_win_log_append_utf8("WARN", "[Connect] Invalid Host or Port (must be non-empty Host and Port 1..65535)");
            return false;
        }
        char pw_utf8[256] = { 0 };
        bool got_pw = rs_prompt_password_modal(
            app->hinst, slit_gui_hwnd(w), app->edit_host, pw_utf8, sizeof(pw_utf8));
        if (!got_pw) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw_utf8, .size = sizeof(pw_utf8) });
            return false;
        }
        bool opened = rs_win_viewer_open(app, &p, proven_u8str_view_from_cstr(pw_utf8));
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw_utf8, .size = sizeof(pw_utf8) });
        if (opened) {
            (void)slit_gui_hide(w);
        } else {
            (void)slit_gui_set_status(w, L"Failed to open session");
            rs_win_log_append_utf8("ERROR", "[Connect] Failed to create viewer window or start session thread");
            rs_win_log_show(app->hinst, nullptr);
        }
        return false;
    }

    default:
        return false;
    }
}

static void rs_conn_on_close(slit_gui_win *w, void *user) {
    (void)w;
    rs_win_app_t *app = (rs_win_app_t *)user;
    if (app != nullptr && app->viewer != nullptr) {
        rs_viewer_close_to_list_ex(app->viewer, false);
    }
    PostQuitMessage(0);
}

int rs_win_app_run(HINSTANCE hInstance) {
    INITCOMMONCONTROLSEX icc = {
        .dwSize = sizeof(icc),
        .dwICC = ICC_BAR_CLASSES | ICC_WIN95_CLASSES,
    };
    (void)InitCommonControlsEx(&icc);

    rs_win_log_init();
    rs_win_app_t app = { 0 };
    app.hinst = hInstance;
    app.alloc = proven_heap_allocator();
    rs_init_ini_path(&app);
    rs_load_config_from_disk(&app);
    app.selected_idx = app.profiles.count > 0u ? 0 : -1;
    rs_load_editor_from_selected(&app);

    slit_gui_desc desc = {
        .kind = SLIT_GUI_PANEL,
        .title = L"RubraSpice \u2014 Connections",
        .describe = rs_conn_describe,
        .on_event = rs_conn_on_event,
        .on_close = rs_conn_on_close,
        .user = &app,
        .flags = SLIT_GUI_UNICODE_GLYPHS,
        .width_dip = 540,
        .height_dip = 420,
        .edit_lines = 1,
    };
    if (slit_gui_create(&desc, &app.conn_win) != SLIT_GUI_OK || app.conn_win == nullptr) {
        rs_win_log_shutdown();
        return 1;
    }
    SetWindowTextW(slit_gui_hwnd(app.conn_win), L"RubraSpice \u2014 Connections");
    rs_apply_window_icon(slit_gui_hwnd(app.conn_win), hInstance);

    MSG msg = { 0 };
    for (;;) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) break;
        if (gm < 0) {
            msg.wParam = 1u;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.viewer != nullptr) {
        rs_viewer_close_to_list_ex(app.viewer, false);
    }
    rs_win_info_close();
    rs_win_log_close_window();
    rs_win_log_shutdown();
    return (int)msg.wParam;
}

#endif /* _WIN32 */
