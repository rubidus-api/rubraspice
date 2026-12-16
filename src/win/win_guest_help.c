/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_guest_help.h"
#include "win_modal.h"
#include "win_resources.h"
#include "rs_webdav.h"

#include <shellapi.h>
#include <stdio.h>
#include <string.h>

enum {
    RS_GH_ID_STATUS   = 5101,
    RS_GH_ID_GUIDE    = 5102,
    RS_GH_ID_VIRTIO   = 5103,
    RS_GH_ID_SPICE    = 5104,
    RS_GH_ID_COPY     = 5105,
    RS_GH_ID_CLOSE    = 5106,
    RS_GH_TIMER_ID    = 1,
    RS_GH_BTN_COUNT   = 4,
};

static const wchar_t k_gh_virtio_url[] =
    L"https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/";
static const wchar_t k_gh_spice_url[] = L"https://www.spice-space.org/download.html";

static const wchar_t k_gh_guide[] =
    L"WHAT THE GUEST NEEDS\r\n"
    L"====================\r\n"
    L"RubraSpice cannot push installers into a guest that has no vdagent yet, so the\r\n"
    L"first install goes through a virtual CD-ROM (or a USB stick via USB Devices...).\r\n"
    L"\r\n"
    L"1) Windows guest: drivers and agents (virtio-win)\r\n"
    L"   a. On the host, click \"virtio-win downloads\" and download virtio-win.iso.\r\n"
    L"   b. Attach the ISO to the VM as a CD-ROM.\r\n"
    L"      TrueNAS: Virtual Machines > (VM) > Devices > Add > CD-ROM.\r\n"
    L"   c. In the guest, open the CD and run virtio-win-guest-tools.exe.\r\n"
    L"      It installs the virtio storage, network (NetKVM), serial and balloon\r\n"
    L"      drivers, the QXL display driver, the QEMU guest agent and SPICE vdagent.\r\n"
    L"   d. Reconnect. \"SPICE vdagent\" above should turn OK; clipboard (Clip.),\r\n"
    L"      file upload (Up, drag and drop) and auto-resize then work.\r\n"
    L"   Uploaded and dropped files land in the guest user's Downloads folder\r\n"
    L"   (the guest agent picks it). Windows agents older than late 2019 use the\r\n"
    L"   Desktop instead: reinstall the guest tools to update.\r\n"
    L"\r\n"
    L"2) Shared folder (Share button)\r\n"
    L"   a. Click \"SPICE downloads\" and get spice-webdavd for Windows; install it\r\n"
    L"      in the guest (via the shared CD/USB, or Up once vdagent works).\r\n"
    L"   b. The VM needs a SPICE webdav port device (org.spice-space.webdav.0).\r\n"
    L"   c. In RubraSpice Settings, check \"Enable WebDAV folder sharing\", pick a\r\n"
    L"      Shared folder, and uncheck \"Read-only share\" so the guest can write.\r\n"
    L"   d. Reconnect. The guest sees the folder as a network drive; copy files\r\n"
    L"      into it to move them between guest and host.\r\n"
    L"\r\n"
    L"3) Audio\r\n"
    L"   No virtio driver is involved. The VM needs an Intel HDA sound device\r\n"
    L"   (QEMU: ich9-intel-hda + hda-duplex) with SPICE audio. Windows uses its\r\n"
    L"   built-in \"High Definition Audio Device\" driver.\r\n"
    L"   TrueNAS has no sound option for VMs with a SPICE display; adding one may\r\n"
    L"   need the VM definition (libvirt XML) to be edited on the host.\r\n"
    L"   In RubraSpice Settings, check \"Audio Playback (WASAPI)\" and, for the\r\n"
    L"   microphone, \"Mic Recording (WASAPI)\". Reconnect.\r\n"
    L"   \"Server has no audio playback device\" in Messages & Log means the VM\r\n"
    L"   has no sound device.\r\n"
    L"\r\n"
    L"4) Graphics\r\n"
    L"   QXL (installed by guest tools) and virtio-gpu are 2D only. Choose scaling\r\n"
    L"   and resolution with Res.; auto-resize needs SPICE vdagent.\r\n"
    L"\r\n"
    L"Linux guests\r\n"
    L"   Drivers are built into the kernel. Install the distribution packages\r\n"
    L"   spice-vdagent (and spice-webdavd for the shared folder), then reconnect.\r\n";

static HWND                         g_gh_hwnd = nullptr;
static HWND                         g_gh_status = nullptr;
static HWND                         g_gh_guide = nullptr;
static HWND                         g_gh_btns[RS_GH_BTN_COUNT] = { nullptr };
static HWND                         g_gh_close = nullptr;
static HFONT                        g_gh_ui_font = nullptr;
static HFONT                        g_gh_mono_font = nullptr;
static bool                         g_gh_cls_reg = false;
static rs_win_session_t            *g_gh_sess = nullptr;
static const rs_global_settings_t  *g_gh_settings = nullptr;

static const char *rs_gh_mark(bool ok) {
    return ok ? "[ OK ]" : "[ -- ]";
}

static void rs_gh_refresh_status(void) {
    if (g_gh_status == nullptr || !IsWindow(g_gh_status)) return;
    char buf[1024];
    int n = 0;
    if (g_gh_sess == nullptr) {
        n = snprintf(buf, sizeof(buf), "No active session. Connect to a VM to see what its guest has.");
    } else {
        rs_win_session_info_t info;
        rs_win_session_get_info(g_gh_sess, &info);
        const rs_global_settings_t *st = g_gh_settings;
        bool connected = (info.phase == RS_SESS_CONNECTED);

        const char *vd_txt = info.vdagent_connected
            ? "connected"
            : "not running in the guest (see 1)";

        char wd_dir[RS_PROFILE_CA_CAP];
        bool wd_ro = true;
        bool wd_ok = rs_win_session_get_webdav_active(g_gh_sess, wd_dir, sizeof(wd_dir), &wd_ro);
        bool wd_cfg_on = (st != nullptr && st->webdav_enabled);
        const char *wd_cfg_dir = (st != nullptr) ? st->webdav_share_dir : "";
        bool wd_reconnect = rs_share_reconnect_pending(
            wd_ok, wd_dir, wd_ro, wd_cfg_on, wd_cfg_dir, st != nullptr ? st->webdav_readonly : true);
        const char *wd_txt;
        switch (rs_share_state(wd_cfg_on, wd_cfg_dir, wd_ok, wd_ro)) {
        case RS_SHARE_ACTIVE_RO:
            wd_txt = wd_reconnect
                ? "channel up, read-only (guest cannot copy files in); Settings changed: reconnect"
                : "channel up, read-only (guest cannot copy files in)";
            break;
        case RS_SHARE_ACTIVE_RW:
            wd_txt = wd_reconnect ? "channel up, read/write; Settings changed: reconnect"
                                  : "channel up, read/write";
            break;
        case RS_SHARE_WAITING:
            wd_txt = "on in Settings, but no channel (see 2; reconnect after changes)";
            break;
        case RS_SHARE_OFF:
        default:
            wd_txt = "off in Settings (see 2)";
            break;
        }

        const char *pb_txt;
        if (info.pb_connected) {
            pb_txt = "connected";
        } else if (st == nullptr || !st->audio_playback_enabled) {
            pb_txt = "off in Settings (see 3)";
        } else {
            pb_txt = "no sound device in the VM, or not connected yet (see 3)";
        }

        const char *rec_txt;
        if (info.rec_connected) {
            rec_txt = "connected";
        } else if (st == nullptr || !st->audio_record_enabled) {
            rec_txt = "off in Settings (see 3)";
        } else {
            rec_txt = "no sound input in the VM, or not connected yet (see 3)";
        }

        n = snprintf(
            buf, sizeof(buf),
            "Session: %s   (status refreshes every second)\r\n"
            "%s SPICE vdagent (clipboard, file upload, auto-resize): %s\r\n"
            "%s Shared folder (WebDAV, Share button): %s\r\n"
            "%s Audio playback: %s\r\n"
            "%s Microphone: %s",
            connected ? "connected" : "not connected",
            rs_gh_mark(info.vdagent_connected), vd_txt,
            rs_gh_mark(wd_ok), wd_txt,
            rs_gh_mark(info.pb_connected), pb_txt,
            rs_gh_mark(info.rec_connected), rec_txt);
    }
    if (n < 0) return;
    wchar_t wbuf[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, buf, -1, wbuf, 1024) <= 0) return;
    wbuf[1023] = L'\0';

    /* Skip identical text so the control does not flicker every second. */
    wchar_t cur[1024];
    GetWindowTextW(g_gh_status, cur, 1024);
    if (wcscmp(cur, wbuf) != 0) {
        SetWindowTextW(g_gh_status, wbuf);
    }
}

static void rs_gh_copy_all(void) {
    if (g_gh_status == nullptr || g_gh_guide == nullptr) return;
    int ls = GetWindowTextLengthW(g_gh_status);
    int lg = GetWindowTextLengthW(g_gh_guide);
    if (ls < 0 || lg < 0) return;
    size_t total = (size_t)ls + 4u + (size_t)lg + 1u;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, total * sizeof(wchar_t));
    if (hg == nullptr) return;
    wchar_t *dst = (wchar_t *)GlobalLock(hg);
    if (dst == nullptr) {
        GlobalFree(hg);
        return;
    }
    GetWindowTextW(g_gh_status, dst, ls + 1);
    wcscpy(dst + ls, L"\r\n\r\n");
    GetWindowTextW(g_gh_guide, dst + ls + 4, lg + 1);
    GlobalUnlock(hg);
    if (OpenClipboard(g_gh_hwnd)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, hg) != nullptr) {
            hg = nullptr;
        }
        CloseClipboard();
    }
    if (hg != nullptr) GlobalFree(hg);
}

static void rs_gh_layout(HWND hwnd) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    int dpi = rs_win_get_dpi(hwnd);
    int pad = rs_win_scale_px(10, dpi);
    int gap = rs_win_scale_px(8, dpi);
    int btn_h = rs_win_scale_px(26, dpi);
    static const int k_btn_w96[RS_GH_BTN_COUNT] = { 150, 130, 70, 70 };
    int x = pad;
    for (int i = 0; i < RS_GH_BTN_COUNT; ++i) {
        int bw = rs_win_scale_px(k_btn_w96[i], dpi);
        if (g_gh_btns[i] != nullptr) MoveWindow(g_gh_btns[i], x, pad, bw, btn_h, TRUE);
        x += bw + gap;
    }
    int y = pad + btn_h + pad;
    int ew = cw - pad * 2;
    if (ew < 80) ew = 80;
    int sh = rs_win_scale_px(112, dpi);
    if (g_gh_status != nullptr) MoveWindow(g_gh_status, pad, y, ew, sh, TRUE);
    y += sh + gap;
    int gh = ch - y - pad;
    if (gh < 40) gh = 40;
    if (g_gh_guide != nullptr) MoveWindow(g_gh_guide, pad, y, ew, gh, TRUE);
}

static void rs_gh_apply_fonts(int dpi, bool redraw) {
    HFONT stock_gui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT new_ui = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT new_mono = rs_win_create_ui_font_pt(dpi, 10, true);
    HFONT ui_f = (new_ui != nullptr) ? new_ui : stock_gui;
    HFONT mono_f = (new_mono != nullptr) ? new_mono : stock_gui;
    for (int i = 0; i < RS_GH_BTN_COUNT; ++i) {
        if (g_gh_btns[i] != nullptr) SendMessageW(g_gh_btns[i], WM_SETFONT, (WPARAM)ui_f, redraw);
    }
    if (g_gh_status != nullptr) SendMessageW(g_gh_status, WM_SETFONT, (WPARAM)mono_f, redraw);
    if (g_gh_guide != nullptr) SendMessageW(g_gh_guide, WM_SETFONT, (WPARAM)mono_f, redraw);
    if (g_gh_ui_font != nullptr) DeleteObject(g_gh_ui_font);
    if (g_gh_mono_font != nullptr) DeleteObject(g_gh_mono_font);
    g_gh_ui_font = new_ui;
    g_gh_mono_font = new_mono;
}

static void rs_gh_open_url(HWND hwnd, const wchar_t *url) {
    (void)ShellExecuteW(hwnd, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

static LRESULT CALLBACK rs_gh_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        rs_gh_layout(hwnd);
        return 0;

    case WM_DPICHANGED: {
        const RECT *sug = (const RECT *)lp;
        if (sug != nullptr) {
            SetWindowPos(
                hwnd, nullptr,
                sug->left, sug->top,
                sug->right - sug->left, sug->bottom - sug->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        rs_gh_apply_fonts(HIWORD(wp), true);
        rs_gh_layout(hwnd);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_TIMER:
        if (wp == RS_GH_TIMER_ID) rs_gh_refresh_status();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case RS_GH_ID_VIRTIO:
            rs_gh_open_url(hwnd, k_gh_virtio_url);
            return 0;
        case RS_GH_ID_SPICE:
            rs_gh_open_url(hwnd, k_gh_spice_url);
            return 0;
        case RS_GH_ID_COPY:
            rs_gh_copy_all();
            return 0;
        case RS_GH_ID_CLOSE:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, RS_GH_TIMER_ID);
        g_gh_hwnd = nullptr;
        g_gh_sess = nullptr;
        g_gh_status = nullptr;
        g_gh_guide = nullptr;
        for (int i = 0; i < RS_GH_BTN_COUNT; ++i) g_gh_btns[i] = nullptr;
        g_gh_close = nullptr;
        return 0;

    case WM_NCDESTROY:
        if (g_gh_ui_font != nullptr) {
            DeleteObject(g_gh_ui_font);
            g_gh_ui_font = nullptr;
        }
        if (g_gh_mono_font != nullptr) {
            DeleteObject(g_gh_mono_font);
            g_gh_mono_font = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void rs_win_guest_help_show(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess,
    const rs_global_settings_t *settings) {
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);
    g_gh_sess = sess;
    g_gh_settings = settings;

    if (g_gh_hwnd != nullptr && IsWindow(g_gh_hwnd)) {
        ShowWindow(g_gh_hwnd, IsIconic(g_gh_hwnd) ? SW_RESTORE : SW_SHOWNORMAL);
        SetForegroundWindow(g_gh_hwnd);
        rs_gh_refresh_status();
        return;
    }

    static const wchar_t k_cls[] = L"RubraSpiceGuestHelpWin";
    if (!g_gh_cls_reg) {
        WNDCLASSEXW wc = {
            .cbSize = sizeof(wc),
            .lpfnWndProc = rs_gh_wndproc,
            .hInstance = hinst,
            .hIcon = rs_win_load_app_icon(hinst, false),
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
            .hIconSm = rs_win_load_app_icon(hinst, true),
        };
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        g_gh_cls_reg = true;
    }

    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    g_gh_hwnd = CreateWindowExW(
        0, k_cls, L"RubraSpice — Guest Setup",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rs_win_scale_px(760, odpi), rs_win_scale_px(640, odpi),
        owner, nullptr, hinst, nullptr);
    if (g_gh_hwnd == nullptr) return;

    static const struct { int id; const wchar_t *label; } k_btns[RS_GH_BTN_COUNT] = {
        { RS_GH_ID_VIRTIO, L"virtio-win downloads" },
        { RS_GH_ID_SPICE,  L"SPICE downloads" },
        { RS_GH_ID_COPY,   L"Copy" },
        { RS_GH_ID_CLOSE,  L"Close" },
    };
    for (int i = 0; i < RS_GH_BTN_COUNT; ++i) {
        g_gh_btns[i] = CreateWindowExW(
            0, L"BUTTON", k_btns[i].label,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)k_btns[i].id, hinst, nullptr);
    }
    g_gh_close = g_gh_btns[RS_GH_BTN_COUNT - 1];
    g_gh_status = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
        0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)RS_GH_ID_STATUS, hinst, nullptr);
    g_gh_guide = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", k_gh_guide,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
        0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)RS_GH_ID_GUIDE, hinst, nullptr);

    rs_gh_apply_fonts(rs_win_get_dpi(g_gh_hwnd), false);
    rs_gh_layout(g_gh_hwnd);
    rs_gh_refresh_status();
    SetTimer(g_gh_hwnd, RS_GH_TIMER_ID, 1000u, nullptr);
}

void rs_win_guest_help_close(void) {
    g_gh_sess = nullptr;
    if (g_gh_hwnd != nullptr && IsWindow(g_gh_hwnd)) {
        DestroyWindow(g_gh_hwnd);
    }
}

#endif /* _WIN32 */
