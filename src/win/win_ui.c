/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui.h"
#include "win_session.h"

#include "proven.h"
#include "rs_inputs.h"
#include "rs_profiles.h"

#include "slit_gui.h"

#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RS_IDI_APP_ICON 1

enum {
    ID_CONN_ROW_BASE  = 1000,
    ID_CONN_EDIT_NAME = 2001,
    ID_CONN_EDIT_HOST = 2002,
    ID_CONN_EDIT_PORT = 2003,
    ID_CONN_CHK_TLS   = 2004,
    ID_CONN_EDIT_CA   = 2005,
    ID_CONN_BTN_CONN  = 2010,
    ID_CONN_BTN_SAVE  = 2011,
    ID_CONN_BTN_NEW   = 2012,
    ID_CONN_BTN_DEL   = 2013,

    ID_TB_PIN         = 3001,
    ID_TB_CAD         = 3002,
    ID_TB_FIT         = 3003,
    ID_TB_CAPTURE     = 3004,
    ID_TB_DISCONNECT  = 3005,

    IDT_TB_AUTOHIDE   = 1,
};

typedef struct rs_viewer_win rs_viewer_win_t;

struct rs_win_app {
    HINSTANCE        hinst;
    proven_allocator_t alloc;
    wchar_t          ini_path[MAX_PATH];
    rs_profile_list_t profiles;
    int              selected_idx;

    wchar_t          edit_name[RS_PROFILE_NAME_CAP];
    wchar_t          edit_host[RS_PROFILE_HOST_CAP];
    wchar_t          edit_port[16];
    wchar_t          edit_ca[RS_PROFILE_CA_CAP];
    bool             edit_tls;

    slit_gui_win    *conn_win;
    rs_viewer_win_t *viewer;
};

struct rs_viewer_win {
    rs_win_app_t     *app;
    HWND              hwnd;
    HWND              tb_hwnd;
    slit_gui_win     *tb_slit;
    rs_win_session_t *sess;

    bool              tb_pinned;
    bool              tb_floating_vis;
    bool              fit_scale;
    bool              captured;
    bool              disconnecting;

    uint64_t          cursor_gen;
    HCURSOR           guest_cursor;
    bool              cursor_visible;

    bool              have_last_pt;
    POINT             last_pt;
};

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

static void rs_init_ini_path(rs_win_app_t *app) {
    wchar_t appdata[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
        _snwprintf(app->ini_path, MAX_PATH, L"%ls\\RubraSpice", appdata);
        app->ini_path[MAX_PATH - 1] = L'\0';
        (void)CreateDirectoryW(app->ini_path, nullptr);
        _snwprintf(app->ini_path, MAX_PATH, L"%ls\\RubraSpice\\profiles.ini", appdata);
        app->ini_path[MAX_PATH - 1] = L'\0';
    } else {
        wcsncpy(app->ini_path, L"profiles.ini", MAX_PATH - 1u);
    }
}

static void rs_load_profiles_from_disk(rs_win_app_t *app) {
    rs_profile_list_init(&app->profiles);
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
                rs_profile_list_t parsed;
                if (proven_is_ok(rs_profiles_parse(
                        &parsed,
                        (proven_u8str_view_t){ .ptr = buf.value.ptr, .size = got }))) {
                    app->profiles = parsed;
                }
            }
            app->alloc.free_fn(app->alloc.ctx, buf.value.ptr);
        }
    }
    CloseHandle(hf);
}

static bool rs_save_profiles_to_disk(rs_win_app_t *app) {
    proven_u8str_t formatted = { 0 };
    if (!proven_is_ok(rs_profiles_format(&app->profiles, app->alloc, &formatted))) {
        return false;
    }
    proven_u8str_view_t fv = proven_u8str_as_view(&formatted);
    HANDLE hf = CreateFileW(
        app->ini_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0u;
        ok = (fv.size == 0u) ||
             (WriteFile(hf, fv.ptr, (DWORD)fv.size, &wrote, nullptr) && wrote == (DWORD)fv.size);
        CloseHandle(hf);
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
        app->edit_tls = true;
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
        RegisterClassW(&wc);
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

    if (owner != nullptr) EnableWindow(owner, FALSE);
    SetFocus(st.edit);

    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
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

    bool ok = st.accepted && rs_wide_to_utf8(st.pw_buf, out_pw_utf8, out_cap);
    SecureZeroMemory(st.pw_buf, sizeof(st.pw_buf));
    return ok;
}

/* ---- Viewer + Floating Top Toolbar ---- */
static rs_rect_i32_t rs_viewer_target_rect(const rs_viewer_win_t *vw, int cw, int ch, uint32_t gw, uint32_t gh) {
    int top_inset = 0;
    if (vw->tb_pinned && vw->tb_slit != nullptr) {
        top_inset = slit_gui_px(vw->tb_slit, 38);
    }
    if (!vw->fit_scale && gw > 0u && gh > 0u) {
        int avail_h = ch - top_inset;
        int w = (int)gw;
        int h = (int)gh;
        int l = (cw > w) ? ((cw - w) / 2) : 0;
        int t = top_inset + ((avail_h > h) ? ((avail_h - h) / 2) : 0);
        return (rs_rect_i32_t){ .left = l, .top = t, .right = l + w, .bottom = t + h };
    }
    return rs_compute_fit_rect(cw, ch, gw, gh, top_inset);
}

static void rs_viewer_layout_toolbar(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->tb_hwnd == nullptr || vw->tb_slit == nullptr) return;
    RECT cr;
    GetClientRect(vw->hwnd, &cr);
    int cw = cr.right - cr.left;
    int tb_h = slit_gui_px(vw->tb_slit, 38);
    if (vw->tb_pinned) {
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, 0, 0, cw, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else if (vw->tb_floating_vis) {
        int max_w = slit_gui_px(vw->tb_slit, 680);
        int tb_w = cw < max_w ? cw : max_w;
        int x = (cw - tb_w) / 2;
        SetWindowPos(
            vw->tb_hwnd, HWND_TOP, x, 0, tb_w, tb_h,
            SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else {
        ShowWindow(vw->tb_hwnd, SW_HIDE);
    }
}

static void rs_viewer_release_capture(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->captured) {
        vw->captured = false;
        ClipCursor(nullptr);
        ReleaseCapture();
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    }
    if (vw->sess != nullptr) {
        rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_RELEASE_ALL };
        rs_win_session_enqueue_input(vw->sess, &cmd);
    }
}

static void rs_viewer_update_capture(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr) return;
    if (enable && !vw->captured) {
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
    } else if (!enable && vw->captured) {
        rs_viewer_release_capture(vw);
    }
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
}

static void rs_viewer_close_to_list(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->disconnecting) return;
    vw->disconnecting = true;
    KillTimer(vw->hwnd, IDT_TB_AUTOHIDE);
    rs_viewer_release_capture(vw);
    if (vw->sess != nullptr) {
        rs_win_session_stop(vw->sess);
        vw->sess = nullptr;
    }
    if (vw->guest_cursor != nullptr) {
        DestroyIcon(vw->guest_cursor);
        vw->guest_cursor = nullptr;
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
    app->alloc.free_fn(app->alloc.ctx, vw);
    app->viewer = nullptr;
    if (app->conn_win != nullptr) {
        (void)slit_gui_show(app->conn_win);
        (void)slit_gui_invalidate(app->conn_win);
    }
}

static void rs_tb_describe(slit_gui_win *w, void *user) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;
    (void)slit_gui_check(w, ID_TB_PIN, L"Pin Bar", vw->tb_pinned);
    (void)slit_gui_button(w, ID_TB_CAD, L"Ctrl+Alt+Del", 0u);
    (void)slit_gui_check(w, ID_TB_FIT, L"Fit", vw->fit_scale);
    (void)slit_gui_check(w, ID_TB_CAPTURE, L"Capture (Ctrl+Alt+F12)", vw->captured);
    (void)slit_gui_button(w, ID_TB_DISCONNECT, L"Disconnect", SLIT_GUI_CANCEL);

    wchar_t status[160] = L"Connecting...";
    if (vw->sess != nullptr) {
        wchar_t s_msg[128] = { 0 };
        (void)rs_win_session_get_status(vw->sess, s_msg, 128u);
        uint32_t gw = 0u, gh = 0u;
        if (rs_win_session_get_surface_size(vw->sess, &gw, &gh)) {
            _snwprintf(status, 160u, L"%ux%u | %ls", (unsigned)gw, (unsigned)gh, s_msg);
        } else {
            _snwprintf(status, 160u, L"%ls", s_msg);
        }
        status[159] = L'\0';
    }
    (void)slit_gui_text(w, status, SLIT_GUI_MUTED);
}

static bool rs_tb_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    (void)w;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)user;
    switch (e->id) {
    case ID_TB_PIN:
        vw->tb_pinned = (e->value != 0);
        if (!vw->tb_pinned) vw->tb_floating_vis = true;
        rs_viewer_layout_toolbar(vw);
        InvalidateRect(vw->hwnd, nullptr, FALSE);
        SetFocus(vw->hwnd);
        return true;
    case ID_TB_CAD:
        if (vw->sess != nullptr) {
            rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_CTRL_ALT_DEL };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
        SetFocus(vw->hwnd);
        return false;
    case ID_TB_FIT:
        vw->fit_scale = (e->value != 0);
        InvalidateRect(vw->hwnd, nullptr, FALSE);
        SetFocus(vw->hwnd);
        return true;
    case ID_TB_CAPTURE:
        rs_viewer_update_capture(vw, e->value != 0);
        return false;
    case ID_TB_DISCONNECT:
        rs_viewer_close_to_list(vw);
        return false;
    default:
        return false;
    }
}

static LRESULT CALLBACK rs_tb_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    LRESULT slit_res = 0;
    if (vw != nullptr && vw->tb_slit != nullptr &&
        slit_gui_handle_msg(vw->tb_slit, hwnd, msg, wp, lp, &slit_res)) {
        return slit_res;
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
    if (!vw->tb_pinned && cy >= 0 && cy <= 12 && !vw->captured) {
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
        rs_rect_i32_t fit = rs_viewer_target_rect(vw, cr.right, cr.bottom, gw, gh);
        uint32_t gx = 0u, gy = 0u;
        if (rs_map_client_to_guest(cx, cy, fit, gw, gh, &gx, &gy)) {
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

static LRESULT CALLBACK rs_viewer_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = (rs_viewer_win_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        vw = (rs_viewer_win_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        return 0;
    }
    if (vw == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_SIZE:
        rs_viewer_layout_toolbar(vw);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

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
            uint32_t gw = 0u, gh = 0u;
            if (vw->sess != nullptr && rs_win_session_get_surface_size(vw->sess, &gw, &gh)) {
                rs_rect_i32_t fit = rs_viewer_target_rect(vw, cw, ch, gw, gh);
                RECT dst = { fit.left, fit.top, fit.right, fit.bottom };
                RECT r_top = { 0, 0, cw, dst.top };
                RECT r_bot = { 0, dst.bottom, cw, ch };
                RECT r_l = { 0, dst.top, dst.left, dst.bottom };
                RECT r_r = { dst.right, dst.top, cw, dst.bottom };
                if (r_top.bottom > r_top.top) FillRect(hdc, &r_top, bg);
                if (r_bot.bottom > r_bot.top) FillRect(hdc, &r_bot, bg);
                if (r_l.right > r_l.left) FillRect(hdc, &r_l, bg);
                if (r_r.right > r_r.left) FillRect(hdc, &r_r, bg);
                (void)rs_win_session_paint_surface(vw->sess, hdc, dst);
            } else {
                FillRect(hdc, &cr, bg);
            }
            DeleteObject(bg);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_APP_FRAME_READY:
        InvalidateRect(hwnd, nullptr, FALSE);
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
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
        return 0;

    case WM_TIMER:
        if (wp == IDT_TB_AUTOHIDE && !vw->tb_pinned && vw->tb_floating_vis && vw->tb_slit != nullptr) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                RECT cr;
                GetClientRect(hwnd, &cr);
                int tb_h = slit_gui_px(vw->tb_slit, 38);
                if (pt.x < 0 || pt.x > cr.right || pt.y < 0 || pt.y > tb_h + 16) {
                    vw->tb_floating_vis = false;
                    rs_viewer_layout_toolbar(vw);
                    KillTimer(hwnd, IDT_TB_AUTOHIDE);
                    InvalidateRect(hwnd, nullptr, FALSE);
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
                    rs_rect_i32_t fit = rs_viewer_target_rect(vw, cr.right, cr.bottom, gw, gh);
                    if (pt.x >= fit.left && pt.x < fit.right && pt.y >= fit.top && pt.y < fit.bottom) {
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
        if (wp == VK_F12 && ctrl && alt) {
            rs_viewer_update_capture(vw, !vw->captured);
            return 0;
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_F4 && !vw->captured) {
            break; /* Allow normal Alt+F4 close when uncaptured */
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
        if (msg == WM_SYSKEYUP && wp == VK_F4 && !vw->captured) break;
        if (vw->sess != nullptr) {
            uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
            if (sc != 0u) {
                rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_UP, .u1 = sc };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        return 0;
    }

    case WM_KILLFOCUS:
        rs_viewer_release_capture(vw);
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            rs_viewer_release_capture(vw);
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
        if (RegisterClassExW(&vwc) == 0) return false;
        WNDCLASSW twc = {
            .lpfnWndProc = rs_tb_wndproc,
            .hInstance = app->hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .lpszClassName = k_tcls,
        };
        if (RegisterClassW(&twc) == 0) return false;
        cls_reg = true;
    }

    proven_result_mem_mut_t vm = app->alloc.alloc_fn(app->alloc.ctx, sizeof(rs_viewer_win_t), 8u);
    if (!proven_is_ok(vm.err)) return false;
    rs_viewer_win_t *vw = (rs_viewer_win_t *)vm.value.ptr;
    memset(vw, 0, sizeof(*vw));
    vw->app = app;
    vw->tb_pinned = true;
    vw->fit_scale = true;
    vw->cursor_visible = true;

    wchar_t title[128];
    wchar_t wname[RS_PROFILE_NAME_CAP];
    rs_utf8_to_wide(prof->name, wname, RS_PROFILE_NAME_CAP);
    _snwprintf(title, 128u, L"RubraSpice \u2014 %ls", wname);
    title[127] = L'\0';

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
        0, k_vcls, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        vx, vy, vw_w, vw_h,
        nullptr, nullptr, app->hinst, vw);
    if (vw->hwnd == nullptr) {
        app->alloc.free_fn(app->alloc.ctx, vw);
        return false;
    }

    vw->tb_hwnd = CreateWindowExW(
        0, k_tcls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, vw_w, 40, vw->hwnd, nullptr, app->hinst, nullptr);
    if (vw->tb_hwnd != nullptr) {
        SetWindowLongPtrW(vw->tb_hwnd, GWLP_USERDATA, (LONG_PTR)vw);
        slit_gui_desc tbd = {
            .kind = SLIT_GUI_POPUP,
            .describe = rs_tb_describe,
            .on_event = rs_tb_on_event,
            .user = vw,
            .owner = vw->hwnd,
            .flags = SLIT_GUI_COMPACT | SLIT_GUI_UNICODE_GLYPHS,
            .font_dip = 11,
            .edit_lines = 0,
        };
        (void)slit_gui_attach(vw->tb_hwnd, &tbd, &vw->tb_slit);
    }

    if (!proven_is_ok(rs_win_session_start(
            vw->hwnd, prof, password_utf8, !prof->use_tls, &vw->sess))) {
        rs_viewer_close_to_list(vw);
        return false;
    }

    app->viewer = vw;
    rs_viewer_layout_toolbar(vw);
    ShowWindow(vw->hwnd, SW_SHOW);
    UpdateWindow(vw->hwnd);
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
        .buf = app->edit_ca, .cap = (int)RS_PROFILE_CA_CAP, .width = 320,
    };
    (void)slit_gui_put(w, &ed_ca);
    (void)slit_gui_break(w);

    (void)slit_gui_check(w, ID_CONN_CHK_TLS, L"Verify TLS (uncheck for plaintext)", app->edit_tls);
    (void)slit_gui_break(w);
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, ID_CONN_BTN_CONN, L"Connect", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, ID_CONN_BTN_SAVE, L"Save Profile", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_NEW, L"New", 0u);
    (void)slit_gui_button(w, ID_CONN_BTN_DEL, L"Delete", SLIT_GUI_CANCEL);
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

    case ID_CONN_BTN_NEW:
        app->selected_idx = -1;
        rs_load_editor_from_selected(app);
        (void)slit_gui_set_status(w, L"New profile draft");
        return true;

    case ID_CONN_BTN_SAVE: {
        rs_profile_t p;
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Invalid profile (need Name, Host, Port 1..65535)");
            return false;
        }
        if (!proven_is_ok(rs_profile_list_add_or_update(&app->profiles, &p)) ||
            !rs_save_profiles_to_disk(app)) {
            (void)slit_gui_set_status(w, L"Failed to save profiles.ini");
            return false;
        }
        const rs_profile_t *found = rs_profile_list_find(
            &app->profiles, proven_u8str_view_from_cstr(p.name));
        app->selected_idx = found ? (int)(found - app->profiles.items) : -1;
        (void)slit_gui_set_status(w, L"Saved to profiles.ini (passwords never saved)");
        return true;
    }

    case ID_CONN_BTN_DEL:
        if (app->selected_idx >= 0 && (size_t)app->selected_idx < app->profiles.count) {
            proven_u8str_view_t nm = proven_u8str_view_from_cstr(
                app->profiles.items[app->selected_idx].name);
            (void)rs_profile_list_remove(&app->profiles, nm);
            (void)rs_save_profiles_to_disk(app);
            app->selected_idx = app->profiles.count > 0u ? 0 : -1;
            rs_load_editor_from_selected(app);
            (void)slit_gui_set_status(w, L"Deleted profile");
            return true;
        }
        return false;

    case ID_CONN_BTN_CONN: {
        rs_profile_t p;
        if (app->edit_name[0] == L'\0' && app->edit_host[0] != L'\0') {
            wcsncpy(app->edit_name, app->edit_host, RS_PROFILE_NAME_CAP - 1u);
        }
        if (!rs_build_profile_from_editor(app, &p)) {
            (void)slit_gui_set_status(w, L"Enter valid Host and Port (1..65535)");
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
        rs_viewer_close_to_list(app->viewer);
    }
    PostQuitMessage(0);
}

int rs_win_app_run(HINSTANCE hInstance) {
    rs_win_app_t app = { 0 };
    app.hinst = hInstance;
    app.alloc = proven_heap_allocator();
    rs_init_ini_path(&app);
    rs_load_profiles_from_disk(&app);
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
        return 1;
    }
    SetWindowTextW(slit_gui_hwnd(app.conn_win), L"RubraSpice \u2014 Connections");
    rs_apply_window_icon(slit_gui_hwnd(app.conn_win), hInstance);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.viewer != nullptr) {
        rs_viewer_close_to_list(app.viewer);
    }
    return (int)msg.wParam;
}

#endif /* _WIN32 */
