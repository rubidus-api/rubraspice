/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_info.h"
#include "rs_video.h"
#include "win_modal.h"
#include "win_resources.h"
#include "slit_gui.h"
#include "rs_audio.h"
#include "rs_spice_conn.h"
#include "rs_vdagent.h"

#include <stdio.h>
#include <string.h>

enum {
    RS_INFO_ID_EDIT   = 5001,
    RS_INFO_ID_COPY   = 5002,
    RS_INFO_ID_CLOSE  = 5003,
    RS_INFO_TIMER_ID  = 1,
};

static HWND                 g_info_hwnd = nullptr;
static HWND                 g_info_edit = nullptr;
static HWND                 g_info_copy = nullptr;
static HWND                 g_info_close = nullptr;
static HFONT                g_info_font = nullptr;
static HFONT                g_info_ui_font = nullptr;
static bool                 g_info_cls_reg = false;
static rs_win_session_t    *g_info_sess = nullptr;
static rs_global_settings_t g_info_settings;
static rs_scale_mode_t      g_info_scale_mode = RS_SCALE_FIT;
static int                  g_info_client_w = 0;
static int                  g_info_client_h = 0;
static int                  g_info_host_dpi = 96;
static char                 g_info_renderer[48] = "GDI";
static rs_bw_meter_t        g_info_bw;

static const char *rs_phase_label(rs_win_session_phase_t ph) {
    switch (ph) {
    case RS_SESS_CONNECTING:   return "Connecting";
    case RS_SESS_CONNECTED:    return "Connected";
    case RS_SESS_DISCONNECTED: return "Disconnected";
    case RS_SESS_ERROR:        return "Error";
    default:                   return "Unknown";
    }
}

static void rs_info_refresh_text(void) {
    if (g_info_hwnd == nullptr || g_info_edit == nullptr || !IsWindow(g_info_edit)) return;
    if (g_info_sess == nullptr) {
        SetWindowTextW(g_info_edit, L"No active session.\r\n");
        return;
    }

    rs_win_session_info_t info;
    rs_win_session_get_info(g_info_sess, &info);

    uint64_t rx_bps = 0u, tx_bps = 0u;
    rs_bw_meter_sample(&g_info_bw, GetTickCount64(), info.total_rx_bytes, info.total_tx_bytes, &rx_bps, &tx_bps);

    char rx_rate[32], tx_rate[32];
    char tot_rx[32], tot_tx[32];
    char m_rx[32], m_tx[32], d_rx[32], d_tx[32], c_rx[32], c_tx[32], i_rx[32], i_tx[32];
    char pb_rx[32], pb_tx[32], rec_rx[32], rec_tx[32];
    char cache_used[32], cache_max[32];
    rs_format_rate(rx_bps, rx_rate, sizeof(rx_rate));
    rs_format_rate(tx_bps, tx_rate, sizeof(tx_rate));
    rs_format_bytes(info.total_rx_bytes, tot_rx, sizeof(tot_rx));
    rs_format_bytes(info.total_tx_bytes, tot_tx, sizeof(tot_tx));
    rs_format_bytes(info.main_rx_bytes, m_rx, sizeof(m_rx));
    rs_format_bytes(info.main_tx_bytes, m_tx, sizeof(m_tx));
    rs_format_bytes(info.disp_rx_bytes, d_rx, sizeof(d_rx));
    rs_format_bytes(info.disp_tx_bytes, d_tx, sizeof(d_tx));
    rs_format_bytes(info.cur_rx_bytes, c_rx, sizeof(c_rx));
    rs_format_bytes(info.cur_tx_bytes, c_tx, sizeof(c_tx));
    rs_format_bytes(info.inp_rx_bytes, i_rx, sizeof(i_rx));
    rs_format_bytes(info.inp_tx_bytes, i_tx, sizeof(i_tx));
    rs_format_bytes(info.pb_rx_bytes, pb_rx, sizeof(pb_rx));
    rs_format_bytes(info.pb_tx_bytes, pb_tx, sizeof(pb_tx));
    rs_format_bytes(info.rec_rx_bytes, rec_rx, sizeof(rec_rx));
    rs_format_bytes(info.rec_tx_bytes, rec_tx, sizeof(rec_tx));
    rs_format_bytes((uint64_t)info.cache_bytes, cache_used, sizeof(cache_used));
    rs_format_bytes((uint64_t)info.cache_max_bytes, cache_max, sizeof(cache_max));

    uint64_t up_sec = info.uptime_ms / 1000u;
    unsigned uh = (unsigned)(up_sec / 3600u);
    unsigned um = (unsigned)((up_sec % 3600u) / 60u);
    unsigned us = (unsigned)(up_sec % 60u);

    char forced_str[48];
    if (g_info_settings.force_resolution) {
        snprintf(forced_str, sizeof(forced_str), "%ux%u",
                 (unsigned)g_info_settings.forced_width, (unsigned)g_info_settings.forced_height);
    } else {
        snprintf(forced_str, sizeof(forced_str), "off");
    }

    char xfer_str[320];
    if (info.xfer.active) {
        char done_s[32], tot_s[32];
        rs_format_bytes(info.xfer.bytes_done, done_s, sizeof(done_s));
        rs_format_bytes(info.xfer.bytes_total, tot_s, sizeof(tot_s));
        unsigned pct = 100u;
        if (info.xfer.bytes_total > 0u && info.xfer.bytes_done < info.xfer.bytes_total) {
            double ratio = ((double)info.xfer.bytes_done * 100.0) / (double)info.xfer.bytes_total;
            if (ratio < 0.0) ratio = 0.0;
            if (ratio > 100.0) ratio = 100.0;
            pct = (unsigned)ratio;
        }
        snprintf(xfer_str, sizeof(xfer_str), "%s \"%s\" (%s / %s, %u%%) - %s",
                 info.xfer.is_upload ? "Upload" : "Download",
                 info.xfer.filename, done_s, tot_s, pct, info.xfer.last_status);
    } else if (info.xfer.last_status[0] != '\0') {
        snprintf(xfer_str, sizeof(xfer_str), "Idle (last: %s)", info.xfer.last_status);
    } else {
        snprintf(xfer_str, sizeof(xfer_str), "Idle");
    }

    char pb_audio_str[96], rec_audio_str[96];
    if (info.pb_connected && info.pb_active) {
        snprintf(pb_audio_str, sizeof(pb_audio_str), "%s %uHz %uch%s",
                 rs_audio_mode_name(info.pb_mode), (unsigned)info.pb_freq,
                 (unsigned)info.pb_channels, info.pb_muted ? " (muted)" : "");
    } else if (info.pb_connected) {
        snprintf(pb_audio_str, sizeof(pb_audio_str), "idle");
    } else {
        snprintf(pb_audio_str, sizeof(pb_audio_str), g_info_settings.audio_playback_enabled ? "down" : "disabled");
    }
    if (info.rec_connected && info.rec_active) {
        snprintf(rec_audio_str, sizeof(rec_audio_str), "%s %uHz %uch%s",
                 rs_audio_mode_name(info.rec_mode), (unsigned)info.rec_freq,
                 (unsigned)info.rec_channels, info.rec_muted ? " (muted)" : "");
    } else if (info.rec_connected) {
        snprintf(rec_audio_str, sizeof(rec_audio_str), "idle");
    } else {
        snprintf(rec_audio_str, sizeof(rec_audio_str), g_info_settings.audio_record_enabled ? "down" : "disabled");
    }

    char auth_str[64];
    if (info.auth_mech[0] != '\0' && strcmp(info.auth_mech, "SPICE") != 0) {
        snprintf(auth_str, sizeof(auth_str), "SASL (%s, SSF=%u)",
                 info.auth_mech, (unsigned)info.auth_ssf);
    } else if (info.auth_mech[0] != '\0') {
        snprintf(auth_str, sizeof(auth_str), "SPICE Ticket");
    } else {
        snprintf(auth_str, sizeof(auth_str), "-");
    }

    char vid_dec[96];
    char vid_frames[160];
    rs_video_mask_text(info.video_dec_mask | RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_MJPEG), vid_dec, sizeof(vid_dec));
    {
        size_t vl = 0u;
        vid_frames[0] = '\0';
        for (uint8_t c = 1u; c < RS_VIDEO_CODEC_SLOTS; ++c) {
            uint64_t f = info.disp_stats.stream_frames_by_codec[c];
            uint64_t e = info.disp_stats.stream_errors_by_codec[c];
            if (f == 0u && e == 0u) continue;
            int w = snprintf(vid_frames + vl, sizeof(vid_frames) - vl, "%s%s=%llu%s", vl > 0u ? "  " : "",
                             rs_video_codec_name(c), (unsigned long long)f,
                             e > 0u ? " (errors)" : "");
            if (w < 0 || (size_t)w >= sizeof(vid_frames) - vl) break;
            vl += (size_t)w;
        }
        if (vl == 0u) snprintf(vid_frames, sizeof(vid_frames), "none yet");
    }
    char vid_last[64];
    if (info.disp_stats.streams_created > 0u) {
        snprintf(vid_last, sizeof(vid_last), "%s %ux%u", rs_video_codec_name(info.disp_stats.last_stream_codec),
                 (unsigned)info.disp_stats.last_stream_w, (unsigned)info.disp_stats.last_stream_h);
    } else {
        snprintf(vid_last, sizeof(vid_last), "-");
    }

    char text_u8[6144];
    snprintf(text_u8, sizeof(text_u8),
        "=== Connection ===\r\n"
        "Target:        %s:%u (TLS=%s, Auth=%s)\r\n"
        "Status:        %s (session_id=0x%x, uptime=%02u:%02u:%02u)\r\n"
        "Channels:      Main[%s] Display[%s] Cursor[%s] Inputs[%s] Playback[%s] Record[%s] WebDAV[%s] Smartcard[%s] USB[%u]\r\n"
        "Tunnel:        %s\r\n"
        "\r\n"
        "=== Bandwidth & Traffic ===\r\n"
        "Live Rate:     RX %s   |   TX %s\r\n"
        "Cumulative:    RX %s (%llu msgs)   |   TX %s (%llu msgs)\r\n"
        "  Main:        RX %s   |   TX %s\r\n"
        "  Display:     RX %s   |   TX %s\r\n"
        "  Cursor:      RX %s   |   TX %s\r\n"
        "  Inputs:      RX %s   |   TX %s\r\n"
        "  Playback:    RX %s   |   TX %s\r\n"
        "  Record:      RX %s   |   TX %s\r\n"
        "\r\n"
        "=== Display, Audio & Codecs ===\r\n"
        "Guest Res:     %ux%u\r\n"
        "Monitors:      %u active (max %u)\r\n"
        "Client View:   %dx%d (scale=%s, forced=%s)\r\n"
        "Renderer:      %s\r\n"
        "Host DPI:      %d%% (%d DPI)   |   HiDPI Sync: %s\r\n"
        "Pref Comp:     %s\r\n"
        "Audio:         Playback=%s   |   Record=%s\r\n"
        "Surfaces:      %u active   |   Pixmap Cache: %zu items (%s / %s)\r\n"
        "Draw Ops:      Copy=%llu  Fill=%llu  CopyBits=%llu  StreamFrames=%llu  Msgs=%llu\r\n"
        "Codecs:        LZ=%llu  GLZ=%llu  QUIC=%llu  LZ4=%llu  BITMAP=%llu  JPEG=%llu  CacheHits=%llu\r\n"
        "Video:         decoders=%s   asked first=%s   server %s\r\n"
        "Video Streams: %llu started, last=%s   frames: %s\r\n"
        "\r\n"
        "=== Input, Clipboard & File Transfer ===\r\n"
        "Mouse Mode:    %s\r\n"
        "vdagent:       %s (peer_caps=0x%08x, clip=%s, xfer=%s)\r\n"
        "File Transfer: %s\r\n"
        "WebDAV Share:  %s (reqs=%u)   |   Smartcard: %s (readers=%u)\r\n"
        "USB Redir:     %u/%u active slot(s)\r\n",
        info.host, (unsigned)info.port, info.use_tls ? "yes" : "no", auth_str,
        rs_phase_label(info.phase), (unsigned)info.session_id, uh, um, us,
        info.main_connected ? "up" : "down",
        info.disp_connected ? "up" : "down",
        info.cur_connected ? "up" : "down",
        info.inp_connected ? "up" : "down",
        info.pb_connected ? "up" : "down",
        info.rec_connected ? "up" : "down",
        info.webdav_connected ? "up" : "down",
        info.scard_connected ? "up" : "down",
        (unsigned)info.usb_slot_count,
        info.tunnel,
        rx_rate, tx_rate,
        tot_rx, (unsigned long long)info.total_rx_msgs,
        tot_tx, (unsigned long long)info.total_tx_msgs,
        m_rx, m_tx,
        d_rx, d_tx,
        c_rx, c_tx,
        i_rx, i_tx,
        pb_rx, pb_tx,
        rec_rx, rec_tx,
        (unsigned)info.guest_w, (unsigned)info.guest_h,
        (unsigned)info.monitor_count, (unsigned)info.max_monitors,
        g_info_client_w, g_info_client_h,
        rs_scale_mode_name(g_info_scale_mode), forced_str,
        g_info_renderer,
        (g_info_host_dpi * 100 + 48) / 96, g_info_host_dpi,
        rs_hidpi_sync_name(g_info_settings.hidpi_sync),
        rs_compression_name((rs_spice_image_compression_t)info.preferred_compression),
        pb_audio_str, rec_audio_str,
        (unsigned)info.surface_count, info.cache_items, cache_used, cache_max,
        (unsigned long long)info.disp_stats.draw_copy,
        (unsigned long long)info.disp_stats.draw_fill,
        (unsigned long long)info.disp_stats.copy_bits,
        (unsigned long long)info.disp_stats.stream_frames,
        (unsigned long long)info.disp_stats.msgs_total,
        (unsigned long long)info.disp_stats.img_lz,
        (unsigned long long)info.disp_stats.img_glz,
        (unsigned long long)info.disp_stats.img_quic,
        (unsigned long long)info.disp_stats.img_lz4,
        (unsigned long long)info.disp_stats.img_bitmap,
        (unsigned long long)info.disp_stats.img_jpeg,
        (unsigned long long)info.disp_stats.img_cache_hits,
        vid_dec,
        info.video_pref_first != 0u ? rs_video_codec_name(info.video_pref_first) : "-",
        rs_video_verdict_text((rs_video_verdict_t)info.video_verdict),
        (unsigned long long)info.disp_stats.streams_created, vid_last, vid_frames,
        info.abs_mouse ? "Client (absolute)" : "Server (relative)",
        info.vdagent_connected ? "Connected" : "Not connected",
        (unsigned)info.vdagent_peer_caps,
        rs_clipboard_mode_name(g_info_settings.clipboard_mode),
        g_info_settings.file_xfer_enabled ? "enabled" : "disabled",
        xfer_str,
        info.webdav_connected ? (g_info_settings.webdav_readonly ? "active (RO)" : "active (RW)")
                              : (g_info_settings.webdav_enabled ? "down" : "disabled"),
        (unsigned)info.webdav_reqs,
        info.scard_connected ? "active" : (g_info_settings.smartcard_enabled ? "down" : "disabled"),
        (unsigned)info.scard_readers,
        (unsigned)info.usb_attached_count, (unsigned)info.usb_slot_count);
    text_u8[sizeof(text_u8) - 1u] = '\0';

    wchar_t wbuf[6144];
    wbuf[0] = L'\0';
    (void)MultiByteToWideChar(CP_UTF8, 0, text_u8, -1, wbuf, 6144);
    wbuf[6143] = L'\0';
    SetWindowTextW(g_info_edit, wbuf);
}

static void rs_info_copy_all(void) {
    if (g_info_edit == nullptr || !IsWindow(g_info_edit)) return;
    int len = GetWindowTextLengthW(g_info_edit);
    if (len <= 0) return;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)len + 1u) * sizeof(wchar_t));
    if (hg == nullptr) return;
    wchar_t *dst = (wchar_t *)GlobalLock(hg);
    if (dst == nullptr) {
        GlobalFree(hg);
        return;
    }
    GetWindowTextW(g_info_edit, dst, len + 1);
    GlobalUnlock(hg);
    if (OpenClipboard(g_info_hwnd)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, hg) != nullptr) {
            hg = nullptr;
        }
        CloseClipboard();
    }
    if (hg != nullptr) GlobalFree(hg);
}

static void rs_info_layout(HWND hwnd) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    int dpi = rs_win_get_dpi(hwnd);
    int pad = rs_win_scale_px(10, dpi);
    int btn_h = rs_win_scale_px(26, dpi);
    int btn_w = rs_win_scale_px(88, dpi);
    int gap = rs_win_scale_px(8, dpi);
    int top_bar = btn_h + pad * 2;
    if (g_info_copy != nullptr) {
        MoveWindow(g_info_copy, pad, pad, btn_w, btn_h, TRUE);
    }
    if (g_info_close != nullptr) {
        MoveWindow(g_info_close, pad + btn_w + gap, pad, btn_w, btn_h, TRUE);
    }
    if (g_info_edit != nullptr) {
        int eh = ch - top_bar - pad;
        if (eh < 40) eh = 40;
        int ew = cw - pad * 2;
        if (ew < 80) ew = 80;
        MoveWindow(g_info_edit, pad, top_bar, ew, eh, TRUE);
    }
}

static LRESULT CALLBACK rs_info_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        rs_info_layout(hwnd);
        return 0;

    case WM_DPICHANGED: {
        int new_dpi = HIWORD(wp);
        const RECT *sug = (const RECT *)lp;
        if (sug != nullptr) {
            SetWindowPos(
                hwnd, nullptr,
                sug->left, sug->top,
                sug->right - sug->left, sug->bottom - sug->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        HFONT stock_gui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT new_ui = rs_win_create_ui_font_pt(new_dpi, 10, false);
        HFONT new_mono = rs_win_create_ui_font_pt(new_dpi, 10, true);
        HFONT ui_f = (new_ui != nullptr) ? new_ui : stock_gui;
        HFONT mono_f = (new_mono != nullptr) ? new_mono : stock_gui;
        if (g_info_copy != nullptr) SendMessageW(g_info_copy, WM_SETFONT, (WPARAM)ui_f, TRUE);
        if (g_info_close != nullptr) SendMessageW(g_info_close, WM_SETFONT, (WPARAM)ui_f, TRUE);
        if (g_info_edit != nullptr) SendMessageW(g_info_edit, WM_SETFONT, (WPARAM)mono_f, TRUE);
        if (g_info_ui_font != nullptr) DeleteObject(g_info_ui_font);
        if (g_info_font != nullptr) DeleteObject(g_info_font);
        g_info_ui_font = new_ui;
        g_info_font = new_mono;
        if (g_info_host_dpi < 96) g_info_host_dpi = 96;
        rs_info_layout(hwnd);
        rs_info_refresh_text();
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_TIMER:
        if (wp == RS_INFO_TIMER_ID) {
            rs_info_refresh_text();
        }
        return 0;

    case WM_COMMAND:
        if (LOWORD(wp) == RS_INFO_ID_COPY) {
            rs_info_copy_all();
            return 0;
        }
        if (LOWORD(wp) == RS_INFO_ID_CLOSE) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, RS_INFO_TIMER_ID);
        g_info_hwnd = nullptr;
        g_info_sess = nullptr;
        g_info_edit = nullptr;
        g_info_copy = nullptr;
        g_info_close = nullptr;
        return 0;

    case WM_NCDESTROY:
        if (g_info_font != nullptr) {
            DeleteObject(g_info_font);
            g_info_font = nullptr;
        }
        if (g_info_ui_font != nullptr) {
            DeleteObject(g_info_ui_font);
            g_info_ui_font = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void rs_win_info_update_context(
    rs_win_session_t *sess,
    const rs_global_settings_t *settings,
    rs_scale_mode_t scale_mode,
    int client_w,
    int client_h,
    int host_dpi,
    const char *renderer_name) {
    if (sess != g_info_sess) {
        rs_bw_meter_init(&g_info_bw);
    }
    g_info_sess = sess;
    if (settings != nullptr) {
        g_info_settings = *settings;
    }
    g_info_scale_mode = scale_mode;
    g_info_client_w = client_w;
    g_info_client_h = client_h;
    g_info_host_dpi = (host_dpi >= 96) ? host_dpi : 96;
    snprintf(g_info_renderer, sizeof(g_info_renderer), "%s",
             (renderer_name != nullptr && renderer_name[0] != '\0') ? renderer_name : "GDI");
    if (g_info_hwnd != nullptr && IsWindow(g_info_hwnd)) {
        rs_info_refresh_text();
    }
}

void rs_win_info_show(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess,
    const rs_global_settings_t *settings,
    rs_scale_mode_t scale_mode,
    int client_w,
    int client_h,
    int host_dpi,
    const char *renderer_name) {
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);
    rs_win_info_update_context(
        sess, settings, scale_mode, client_w, client_h, host_dpi, renderer_name);

    if (g_info_hwnd != nullptr && IsWindow(g_info_hwnd)) {
        ShowWindow(g_info_hwnd, IsIconic(g_info_hwnd) ? SW_RESTORE : SW_SHOWNORMAL);
        SetForegroundWindow(g_info_hwnd);
        rs_info_refresh_text();
        return;
    }

    static const wchar_t k_cls[] = L"RubraSpiceInfoWin";
    if (!g_info_cls_reg) {
        WNDCLASSEXW wc = {
            .cbSize = sizeof(wc),
            .lpfnWndProc = rs_info_wndproc,
            .hInstance = hinst,
            .hIcon = rs_win_load_app_icon(hinst, false),
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
            .hIconSm = rs_win_load_app_icon(hinst, true),
        };
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        g_info_cls_reg = true;
    }

    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int ww = rs_win_scale_px(680, odpi);
    int wh = rs_win_scale_px(470, odpi);
    g_info_hwnd = CreateWindowExW(
        0, k_cls, L"RubraSpice - Session Info",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, ww, wh,
        owner, nullptr, hinst, nullptr);
    if (g_info_hwnd == nullptr) return;

    int dpi = rs_win_get_dpi(g_info_hwnd);
    g_info_copy = CreateWindowExW(
        0, L"BUTTON", L"Copy",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        10, 10, 88, 26, g_info_hwnd, (HMENU)(INT_PTR)RS_INFO_ID_COPY, hinst, nullptr);
    g_info_close = CreateWindowExW(
        0, L"BUTTON", L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        106, 10, 88, 26, g_info_hwnd, (HMENU)(INT_PTR)RS_INFO_ID_CLOSE, hinst, nullptr);
    g_info_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
        10, 46, 640, 380, g_info_hwnd, (HMENU)(INT_PTR)RS_INFO_ID_EDIT, hinst, nullptr);

    HFONT stock_gui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    g_info_ui_font = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT ui_f = (g_info_ui_font != nullptr) ? g_info_ui_font : stock_gui;
    SendMessageW(g_info_copy, WM_SETFONT, (WPARAM)ui_f, FALSE);
    SendMessageW(g_info_close, WM_SETFONT, (WPARAM)ui_f, FALSE);
    g_info_font = rs_win_create_ui_font_pt(dpi, 10, true);
    SendMessageW(g_info_edit, WM_SETFONT, (WPARAM)(g_info_font != nullptr ? g_info_font : stock_gui), FALSE);

    rs_info_layout(g_info_hwnd);
    (void)slit_gui_native_attach(g_info_hwnd, nullptr);   /* light or dark (R3.22) */
    rs_info_refresh_text();
    SetTimer(g_info_hwnd, RS_INFO_TIMER_ID, 1000u, nullptr);
}

void rs_win_info_close(void) {
    g_info_sess = nullptr;
    if (g_info_hwnd != nullptr && IsWindow(g_info_hwnd)) {
        DestroyWindow(g_info_hwnd);
    }
}

#endif /* _WIN32 */
