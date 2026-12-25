/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_guest_help.h"
#include "win_modal.h"
#include "win_resources.h"
#include "slit_gui.h"
#include "rs_spice_conn.h"
#include "rs_video.h"
#include "rs_webdav.h"

#include <richedit.h>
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
    RS_GH_ID_TOPICS   = 5107,
    RS_GH_TIMER_ID    = 1,
    RS_GH_ID_USBDK    = 5108,
    RS_GH_BTN_COUNT   = 5,
};

static const wchar_t k_gh_virtio_url[] =
    L"https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/";
static const wchar_t k_gh_spice_url[] = L"https://www.spice-space.org/download.html";


static HWND                         g_gh_hwnd = nullptr;
static HWND                         g_gh_status = nullptr;
static HWND                         g_gh_guide = nullptr;
static HWND                         g_gh_topics = nullptr;
static HMODULE                      g_gh_msftedit = nullptr;
static bool                         g_gh_guide_rich = false;
static COLORREF                     g_gh_text = 0;           /* the guide's text colour */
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
    char buf[1536];
    int n = 0;
    if (g_gh_sess == nullptr) {
        n = snprintf(buf, sizeof(buf), "No active session. Connect to a VM to see what its guest has.");
    } else {
        rs_win_session_info_t info;
        rs_win_session_get_info(g_gh_sess, &info);
        const rs_global_settings_t *st = g_gh_settings;
        bool connected = (info.phase == RS_SESS_CONNECTED);
        /* Known only after the server's channel list arrived; "no" here is
         * certain, unlike a missing connection, which can also mean "not yet". */
        bool no_pb = info.srv_chan_known &&
            !rs_spice_channel_offered(true, info.srv_chan_mask, RS_SPICE_CH_PLAYBACK);
        bool no_rec = info.srv_chan_known &&
            !rs_spice_channel_offered(true, info.srv_chan_mask, RS_SPICE_CH_RECORD);
        bool no_wd = info.srv_chan_known &&
            !rs_spice_channel_offered(true, info.srv_chan_mask, RS_SPICE_CH_WEBDAV);

        const char *vd_txt = info.vdagent_connected
            ? "connected"
            : "not running in the guest (see Windows guest / Linux guest)";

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
            wd_txt = no_wd
                ? "the VM has no webdav port: add it on the host (see Shared folder)"
                : "on in Settings, but no channel (see Shared folder; reconnect after changes)";
            break;
        case RS_SHARE_OFF:
        default:
            wd_txt = "off in Settings (see Shared folder)";
            break;
        }

        const char *pb_txt;
        if (info.pb_connected) {
            pb_txt = "connected";
        } else if (st == nullptr || !st->audio_playback_enabled) {
            pb_txt = "off in Settings (see Sound)";
        } else if (no_pb) {
            pb_txt = "the VM has no SPICE sound device: add one on the host (see Sound)";
        } else {
            pb_txt = "not connected yet, or the server refused it (see Sound, Messages & Log)";
        }

        const char *rec_txt;
        if (info.rec_connected) {
            rec_txt = "connected";
        } else if (st == nullptr || !st->audio_record_enabled) {
            rec_txt = "off in Settings (see Sound)";
        } else if (no_rec) {
            rec_txt = "the VM has no SPICE sound input: add hda-duplex on the host (see Sound)";
        } else {
            rec_txt = "not connected yet, or the server refused it (see Sound, Messages & Log)";
        }

        char vid_txt[200];
        const uint8_t vid_codec = info.disp_stats.last_stream_codec;
        const bool vid_bad = vid_codec < RS_VIDEO_CODEC_SLOTS && (info.video_dropped & RS_VIDEO_BIT(vid_codec)) != 0u;
        if (vid_bad) {
            snprintf(vid_txt, sizeof(vid_txt), "%s from this server cannot be decoded on this PC, usually because of "
                     "4:4:4 color (see Messages & Log)", rs_video_codec_name(vid_codec));
        } else if (info.disp_stats.streams_created > 0u) {
            snprintf(vid_txt, sizeof(vid_txt), "%s; server %s (see Video streaming)",
                     rs_video_codec_name(info.disp_stats.last_stream_codec),
                     rs_video_verdict_text((rs_video_verdict_t)info.video_verdict));
        } else {
            snprintf(vid_txt, sizeof(vid_txt), "no stream yet: play a video; none means streaming is off on the host (see Video streaming)");
        }
        n = snprintf(
            buf, sizeof(buf),
            "Session: %s   (status refreshes every second)\r\n"
            "%s SPICE vdagent (clipboard, file upload, auto-resize): %s\r\n"
            "%s Shared folder (WebDAV, M > Open the Shared Folder): %s\r\n"
            "%s Audio playback: %s\r\n"
            "%s Microphone: %s\r\n"
            "%s Video streams: %s",
            connected ? "connected" : "not connected",
            rs_gh_mark(info.vdagent_connected), vd_txt,
            rs_gh_mark(wd_ok), wd_txt,
            rs_gh_mark(info.pb_connected), pb_txt,
            rs_gh_mark(info.rec_connected), rec_txt,
            rs_gh_mark(info.disp_stats.streams_created > 0u && !vid_bad), vid_txt);
    }
    if (n < 0) return;
    /* The version heads the box, so "Copy" carries it into a bug report. */
    wchar_t wbuf[1600];
    rs_win_title_with_version(wbuf, 64u, nullptr);
    size_t head = wcslen(wbuf);
    wcscpy(wbuf + head, L"\r\n");
    head += 2u;
    if (MultiByteToWideChar(CP_UTF8, 0, buf, -1, wbuf + head, (int)(1600u - head)) <= 0) return;
    wbuf[1599] = L'\0';

    /* Skip identical text so the control does not flicker every second. */
    wchar_t cur[1600];
    GetWindowTextW(g_gh_status, cur, 1600);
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
    static const int k_btn_w96[RS_GH_BTN_COUNT] = { 150, 130, 130, 70, 70 };
    int x = pad;
    for (int i = 0; i < RS_GH_BTN_COUNT; ++i) {
        int bw = rs_win_scale_px(k_btn_w96[i], dpi);
        if (g_gh_btns[i] != nullptr) MoveWindow(g_gh_btns[i], x, pad, bw, btn_h, TRUE);
        x += bw + gap;
    }
    int y = pad + btn_h + pad;
    int ew = cw - pad * 2;
    if (ew < 80) ew = 80;
    int sh = rs_win_scale_px(152, dpi);     /* the version line and six status lines */
    if (g_gh_status != nullptr) MoveWindow(g_gh_status, pad, y, ew, sh, TRUE);
    y += sh + gap;
    int gh = ch - y - pad;
    if (gh < 40) gh = 40;
    int lw = rs_win_scale_px(170, dpi);
    if (lw > ew / 3) lw = ew / 3;
    if (g_gh_topics != nullptr) MoveWindow(g_gh_topics, pad, y, lw, gh, TRUE);
    int gx = pad + lw + gap;
    int gw = cw - pad - gx;
    if (gw < 80) gw = 80;
    if (g_gh_guide != nullptr) MoveWindow(g_gh_guide, gx, y, gw, gh, TRUE);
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
    if (g_gh_topics != nullptr) SendMessageW(g_gh_topics, WM_SETFONT, (WPARAM)ui_f, redraw);
    if (g_gh_ui_font != nullptr) DeleteObject(g_gh_ui_font);
    if (g_gh_mono_font != nullptr) DeleteObject(g_gh_mono_font);
    g_gh_ui_font = new_ui;
    g_gh_mono_font = new_mono;
}

static void rs_gh_open_url(HWND hwnd, const wchar_t *url) {
    (void)ShellExecuteW(hwnd, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

/* Rich Edit asks its parent for no colours. */
static void rs_gh_theme_changed(HWND hwnd, const slit_gui_native_look *look, void *user) {
    (void)hwnd;
    (void)user;
    g_gh_text = look->dark ? look->text : GetSysColor(COLOR_WINDOWTEXT);
    if (g_gh_guide == nullptr || !g_gh_guide_rich) return;
    SendMessageW(g_gh_guide, EM_SETBKGNDCOLOR, 0, (LPARAM)(look->dark ? look->field : GetSysColor(COLOR_WINDOW)));
    CHARFORMAT2W cf = { .cbSize = sizeof(cf), .dwMask = CFM_COLOR, .crTextColor = g_gh_text };
    SendMessageW(g_gh_guide, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
}

static void rs_gh_show_topic(int idx) {
    if (g_gh_guide == nullptr || idx < 0 || (size_t)idx >= k_rs_gh_topic_count) return;
    SetWindowTextW(g_gh_guide, k_rs_gh_topics[idx].body);
    if (g_gh_guide_rich) {
        /* Rich Edit applies the control font only to text set later. */
        HFONT f = (g_gh_mono_font != nullptr) ? g_gh_mono_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        SendMessageW(g_gh_guide, WM_SETFONT, (WPARAM)f, FALSE);
        SendMessageW(g_gh_guide, EM_SETSEL, 0, -1);
        CHARFORMAT2W cf = { .cbSize = sizeof(cf) };
        LOGFONTW lf = { 0 };
        if (GetObjectW(f, sizeof(lf), &lf) != 0) {
            HDC dc = GetDC(g_gh_guide);
            int ppi = (dc != nullptr) ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
            if (dc != nullptr) ReleaseDC(g_gh_guide, dc);
            cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR;
            cf.crTextColor = g_gh_text;
            int h = lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight;
            cf.yHeight = (ppi > 0) ? (LONG)((h * 1440) / ppi) : 200;
            wcsncpy(cf.szFaceName, lf.lfFaceName, LF_FACESIZE - 1);
            SendMessageW(g_gh_guide, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        }
        SendMessageW(g_gh_guide, EM_SETSEL, 0, 0);
    }
    SendMessageW(g_gh_guide, EM_SCROLLCARET, 0, 0);
}

static void rs_gh_open_link(HWND hwnd, CHARRANGE cr) {
    if (g_gh_guide == nullptr || cr.cpMin < 0 || cr.cpMax <= cr.cpMin || cr.cpMax - cr.cpMin > 1000) return;
    wchar_t url[1024];
    TEXTRANGEW tr = { .chrg = cr, .lpstrText = url };
    if (SendMessageW(g_gh_guide, EM_GETTEXTRANGE, 0, (LPARAM)&tr) <= 0) return;
    /* Only web links; the pages contain no other kind. */
    if (_wcsnicmp(url, L"https://", 8) != 0 && _wcsnicmp(url, L"http://", 7) != 0) return;
    /* http://localhost:9843/ is the guest's own WebDAV address, not ours. */
    if (wcsstr(url, L"localhost") != nullptr) return;
    rs_gh_open_url(hwnd, url);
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
        case RS_GH_ID_USBDK:
            rs_win_show_usbdk_guide(hwnd);
            return 0;
        case RS_GH_ID_COPY:
            rs_gh_copy_all();
            return 0;
        case RS_GH_ID_CLOSE:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        case RS_GH_ID_TOPICS:
            if (HIWORD(wp) == LBN_SELCHANGE) rs_gh_show_topic((int)SendMessageW(g_gh_topics, LB_GETCURSEL, 0, 0));
            return 0;
        default:
            break;
        }
        break;

    case WM_NOTIFY: {
        const NMHDR *nh = (const NMHDR *)lp;
        if (nh != nullptr && nh->idFrom == RS_GH_ID_GUIDE && nh->code == EN_LINK) {
            const ENLINK *el = (const ENLINK *)lp;
            if (el->msg == WM_LBUTTONUP) rs_gh_open_link(hwnd, el->chrg);
        }
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, RS_GH_TIMER_ID);
        g_gh_hwnd = nullptr;
        g_gh_sess = nullptr;
        g_gh_status = nullptr;
        g_gh_guide = nullptr;
        g_gh_topics = nullptr;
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
    wchar_t title[80];
    rs_win_title_with_version(title, 80u, L"Guest Setup Help");
    g_gh_hwnd = CreateWindowExW(
        0, k_cls, title,
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rs_win_scale_px(980, odpi), rs_win_scale_px(720, odpi),
        owner, nullptr, hinst, nullptr);
    if (g_gh_hwnd == nullptr) return;

    static const struct { int id; const wchar_t *label; } k_btns[RS_GH_BTN_COUNT] = {
        { RS_GH_ID_VIRTIO, L"virtio-win downloads" },
        { RS_GH_ID_SPICE,  L"SPICE downloads" },
        { RS_GH_ID_USBDK,  L"UsbDk (this PC)..." },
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
    g_gh_topics = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)RS_GH_ID_TOPICS, hinst, nullptr);
    for (size_t i = 0u; i < k_rs_gh_topic_count; ++i) {
        SendMessageW(g_gh_topics, LB_ADDSTRING, 0, (LPARAM)k_rs_gh_topics[i].title);
    }
    /* Rich Edit marks URLs as links (click opens them, select + Ctrl+C copies);
     * a plain EDIT still shows the text if msftedit.dll is missing. */
    if (g_gh_msftedit == nullptr) {
        g_gh_msftedit = LoadLibraryExW(L"msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    bool rich = (g_gh_msftedit != nullptr);
    g_gh_guide = CreateWindowExW(
        WS_EX_CLIENTEDGE, rich ? MSFTEDIT_CLASS : L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
            ES_AUTOVSCROLL | ES_AUTOHSCROLL,
        0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)RS_GH_ID_GUIDE, hinst, nullptr);
    if (g_gh_guide == nullptr && rich) {
        rich = false;
        g_gh_guide = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
                ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            0, 0, 10, 10, g_gh_hwnd, (HMENU)(INT_PTR)RS_GH_ID_GUIDE, hinst, nullptr);
    }
    if (rich && g_gh_guide != nullptr) {
        SendMessageW(g_gh_guide, EM_AUTOURLDETECT, AURL_ENABLEURL, 0);
        SendMessageW(g_gh_guide, EM_SETEVENTMASK, 0, ENM_LINK);
    }
    g_gh_guide_rich = rich;

    rs_gh_apply_fonts(rs_win_get_dpi(g_gh_hwnd), false);
    rs_gh_layout(g_gh_hwnd);
    const slit_gui_native_desc theme = { .changed = rs_gh_theme_changed };   /* light or dark (R3.22) */
    (void)slit_gui_native_attach(g_gh_hwnd, &theme);
    SendMessageW(g_gh_topics, LB_SETCURSEL, 0, 0);
    rs_gh_show_topic(0);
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
