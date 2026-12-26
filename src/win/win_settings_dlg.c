/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_settings_dlg.h"
#include "win_modal.h"
#include "win_resources.h"

#include "slit_gui.h"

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
    ID_SET_CHK_TB_HANDLE  = 6090,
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
    rs_global_settings_t *settings;  /* the caller's copy, written on Save only */
    rs_global_settings_t  cur;       /* what the window shows */
    slit_gui_win         *win;
    bool                  accepted;
    bool                  done;
    wchar_t fw[8], fh[8];
    wchar_t dl_dir[260];
    wchar_t webdav_dir[260];
} rs_settings_dlg_state_t;

/* Image compression choices, in the order shown. */
static const rs_spice_image_compression_t k_comp_vals[] = {
    RS_SPICE_IMAGE_COMPRESSION_LZ, RS_SPICE_IMAGE_COMPRESSION_AUTO_LZ, RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ,
    RS_SPICE_IMAGE_COMPRESSION_GLZ, RS_SPICE_IMAGE_COMPRESSION_QUIC, RS_SPICE_IMAGE_COMPRESSION_LZ4,
    RS_SPICE_IMAGE_COMPRESSION_OFF,
};
static const wchar_t *const k_comp_labels[] = {
    L"LZ (Recommended)", L"Auto LZ", L"Auto GLZ", L"GLZ", L"QUIC", L"LZ4", L"Off (Uncompressed)",
};
#define RS_COMP_ITEM_COUNT ((int)(sizeof(k_comp_vals) / sizeof(k_comp_vals[0])))
_Static_assert(sizeof(k_comp_labels) / sizeof(k_comp_labels[0]) == sizeof(k_comp_vals) / sizeof(k_comp_vals[0]),
               "k_comp_labels must match k_comp_vals");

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

#define RS_SET_LABEL_DIP  206
#define RS_SET_CHOICE_DIP 250
#define RS_SET_CHECK_DIP  240

static void rs_set_label(slit_gui_win *w, const wchar_t *text, int width) {
    slit_gui_box b = { .text = text, .len = -1, .width = width };
    (void)slit_gui_put(w, &b);
}

static void rs_set_choice(slit_gui_win *w, int id, const wchar_t *const *items, int n, int value) {
    if (value < 0 || value >= n) value = 0;
    slit_gui_box b = {
        .id = id, .behaviour = SLIT_GUI_B_PICK, .form = SLIT_GUI_CHOICE,
        .choices = items, .min = 0, .max = n - 1, .value = value, .width = RS_SET_CHOICE_DIP,
    };
    (void)slit_gui_put(w, &b);
}

static void rs_set_check(slit_gui_win *w, int id, const wchar_t *label, bool on, int width, bool enabled) {
    slit_gui_box b = {
        .id = id, .text = label, .len = -1, .behaviour = SLIT_GUI_B_TOGGLE, .value = on ? 1 : 0,
        .width = width, .flags = enabled ? 0u : (unsigned)SLIT_GUI_DISABLED,
    };
    (void)slit_gui_put(w, &b);
}

static void rs_set_edit(slit_gui_win *w, int id, wchar_t *buf, int cap, int width, bool enabled) {
    slit_gui_box b = {
        .id = id, .behaviour = SLIT_GUI_B_EDIT, .buf = buf, .cap = cap, .width = width,
        .flags = enabled ? 0u : (unsigned)SLIT_GUI_DISABLED,
    };
    (void)slit_gui_put(w, &b);
}

static int rs_comp_index(rs_spice_image_compression_t v) {
    for (int i = 0; i < RS_COMP_ITEM_COUNT; ++i) {
        if (k_comp_vals[i] == v) return i;
    }
    return 0;
}

static void rs_settings_describe(slit_gui_win *w, void *user) {
    rs_settings_dlg_state_t *st = (rs_settings_dlg_state_t *)user;
    const rs_global_settings_t *c = &st->cur;

    (void)slit_gui_text(w, L"Connection and display", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_TLS, L"Default new profiles to Verified TLS", c->default_tls, 0, true);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Preferred image compression:", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_COMP, k_comp_labels, RS_COMP_ITEM_COUNT, rs_comp_index(c->preferred_compression));
    (void)slit_gui_break(w);
    rs_set_label(w, L"Default display scaling:", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_SCALE, k_scale_items, RS_SCALE_MODE_COUNT, (int)c->scale_mode);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Host <-> Guest HiDPI sync:", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_HIDPI, k_hidpi_items, RS_HIDPI_SYNC_COUNT, (int)c->hidpi_sync);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Display renderer:", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_RENDERER, k_renderer_items, RS_RENDERER_COUNT, (int)c->renderer);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_FORCE_RES, L"Force guest resolution:", c->force_resolution,
                 RS_SET_LABEL_DIP, true);
    rs_set_edit(w, ID_SET_EDT_FORCE_W, st->fw, (int)(sizeof(st->fw) / sizeof(st->fw[0])), 64, c->force_resolution);
    (void)slit_gui_text(w, L"x", SLIT_GUI_MUTED);
    rs_set_edit(w, ID_SET_EDT_FORCE_H, st->fh, (int)(sizeof(st->fh) / sizeof(st->fh[0])), 64, c->force_resolution);
    (void)slit_gui_break(w);

    (void)slit_gui_text(w, L"Viewer and input", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_PIN_TB, L"Pin viewer toolbar by default", c->toolbar_pinned, 0, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_TB_HANDLE, L"Toolbar handle when not pinned (off: the toolbar shows at the top edge on mouse hover)",
                 c->toolbar_handle, 0, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_AUTO_CAP, L"Auto-enable Input Capture in Fullscreen", c->auto_capture_fullscreen, 0, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_CAP_CONN, L"Enable Input Capture automatically on connect", c->capture_on_connect, 0, true);
    (void)slit_gui_break(w);

    (void)slit_gui_text(w, L"Clipboard and files", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Clipboard sharing (vdagent):", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_CLIP, k_clip_items, RS_CLIP_MODE_COUNT, (int)c->clipboard_mode);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_XFER, L"Enable vdagent file upload / download", c->file_xfer_enabled, 0, true);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Guest -> Host download policy:", RS_SET_LABEL_DIP);
    rs_set_choice(w, ID_SET_CMB_DL_POL, k_dl_policy_items, RS_DL_POLICY_COUNT, (int)c->download_policy);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Download folder (blank: default):", RS_SET_LABEL_DIP);
    rs_set_edit(w, ID_SET_EDT_DL_DIR, st->dl_dir, (int)(sizeof(st->dl_dir) / sizeof(st->dl_dir[0])),
                RS_SET_CHOICE_DIP, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_WEBDAV, L"Enable WebDAV folder sharing", c->webdav_enabled, RS_SET_LABEL_DIP, true);
    rs_set_check(w, ID_SET_CHK_WEBDAV_RO, L"Read-only share", c->webdav_readonly, 0, c->webdav_enabled);
    (void)slit_gui_break(w);
    rs_set_label(w, L"Shared folder:", RS_SET_LABEL_DIP);
    rs_set_edit(w, ID_SET_EDT_WEBDAV_DIR, st->webdav_dir,
                (int)(sizeof(st->webdav_dir) / sizeof(st->webdav_dir[0])), 190, c->webdav_enabled);
    (void)slit_gui_button(w, ID_SET_BTN_WEBDAV_BROWSE, L"Browse...",
                          c->webdav_enabled ? 0u : (unsigned)SLIT_GUI_DISABLED);
    (void)slit_gui_break(w);

    (void)slit_gui_text(w, L"Devices and log", SLIT_GUI_HEADING | SLIT_GUI_BOLD);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_AUDIO_PB, L"Audio Playback (WASAPI)", c->audio_playback_enabled, RS_SET_LABEL_DIP, true);
    rs_set_check(w, ID_SET_CHK_AUDIO_REC, L"Mic Recording (WASAPI)", c->audio_record_enabled, 0, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_SMARTCARD, L"Enable Smartcard redirection (PC/SC)", c->smartcard_enabled, 0, true);
    (void)slit_gui_break(w);
    rs_set_check(w, ID_SET_CHK_LOG_OPEN, L"Auto-open Log on error", c->log_auto_open_on_error, RS_SET_LABEL_DIP, true);
    rs_set_check(w, ID_SET_CHK_LOG_VERB, L"Verbose logging", c->log_verbose, 0, true);
    (void)slit_gui_break(w);
    (void)slit_gui_break(w);

    (void)slit_gui_button(w, IDOK, L"Save", SLIT_GUI_DEFAULT);
    (void)slit_gui_button(w, IDCANCEL, L"Cancel", SLIT_GUI_CANCEL);
}

/* Converts a UTF-16 path to the UTF-8 field; false when it does not fit. */
static bool rs_settings_path_out(const wchar_t *src, char *dst, int cap) {
    if (src[0] == L'\0') {
        dst[0] = '\0';
        return true;
    }
    return WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, nullptr, nullptr) > 0;
}

static void rs_settings_save(slit_gui_win *w, rs_settings_dlg_state_t *st) {
    rs_global_settings_t out = st->cur;
    uint32_t pw = 0u, ph = 0u;
    if (rs_win_parse_u32_strict(st->fw, 1u, 65535u, &pw)) out.forced_width = pw;
    if (rs_win_parse_u32_strict(st->fh, 1u, 65535u, &ph)) out.forced_height = ph;
    if (!rs_settings_path_out(st->dl_dir, out.download_dir, (int)sizeof(out.download_dir))) {
        (void)slit_gui_set_status(w, L"Download folder path is too long (UTF-8 limit is 259 bytes).");
        return;
    }
    if (!rs_settings_path_out(st->webdav_dir, out.webdav_share_dir, (int)sizeof(out.webdav_share_dir))) {
        (void)slit_gui_set_status(w, L"Shared folder path is too long (UTF-8 limit is 259 bytes).");
        return;
    }
    rs_settings_normalize(&out);
    *st->settings = out;
    st->accepted = true;
    (void)slit_gui_close(w);
}

static void rs_settings_browse_webdav(slit_gui_win *w, rs_settings_dlg_state_t *st) {
    BROWSEINFOW bi = {
        .hwndOwner = slit_gui_hwnd(w),
        .lpszTitle = L"Select folder to share over SPICE WebDAV",
        .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE,
    };
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl == nullptr) return;
    wchar_t picked[MAX_PATH] = { 0 };
    if (SHGetPathFromIDListW(pidl, picked)) {
        (void)lstrcpynW(st->webdav_dir, picked, (int)(sizeof(st->webdav_dir) / sizeof(st->webdav_dir[0])));
    }
    CoTaskMemFree(pidl);
}

static bool rs_settings_on_event(slit_gui_win *w, const slit_gui_event *e, void *user) {
    rs_settings_dlg_state_t *st = (rs_settings_dlg_state_t *)user;
    rs_global_settings_t *c = &st->cur;
    const bool on = e->value != 0;
    switch (e->id) {
    case ID_SET_CHK_TLS:       c->default_tls = on; break;
    case ID_SET_CMB_COMP:
        if (e->value >= 0 && e->value < RS_COMP_ITEM_COUNT) c->preferred_compression = k_comp_vals[e->value];
        break;
    case ID_SET_CMB_SCALE:
        if (e->value >= 0 && e->value < RS_SCALE_MODE_COUNT) c->scale_mode = (rs_scale_mode_t)e->value;
        break;
    case ID_SET_CMB_HIDPI:
        if (e->value >= 0 && e->value < RS_HIDPI_SYNC_COUNT) c->hidpi_sync = (rs_hidpi_sync_t)e->value;
        break;
    case ID_SET_CMB_RENDERER:
        if (e->value >= 0 && e->value < RS_RENDERER_COUNT) c->renderer = (rs_renderer_mode_t)e->value;
        break;
    case ID_SET_CHK_FORCE_RES: c->force_resolution = on; break;
    case ID_SET_CHK_PIN_TB:    c->toolbar_pinned = on; break;
    case ID_SET_CHK_TB_HANDLE: c->toolbar_handle = on; break;
    case ID_SET_CHK_AUTO_CAP:  c->auto_capture_fullscreen = on; break;
    case ID_SET_CHK_CAP_CONN:  c->capture_on_connect = on; break;
    case ID_SET_CMB_CLIP:
        if (e->value >= 0 && e->value < RS_CLIP_MODE_COUNT) c->clipboard_mode = (rs_clipboard_mode_t)e->value;
        break;
    case ID_SET_CHK_XFER:      c->file_xfer_enabled = on; break;
    case ID_SET_CMB_DL_POL:
        if (e->value >= 0 && e->value < RS_DL_POLICY_COUNT) c->download_policy = (rs_download_policy_t)e->value;
        break;
    case ID_SET_CHK_AUDIO_PB:  c->audio_playback_enabled = on; break;
    case ID_SET_CHK_AUDIO_REC: c->audio_record_enabled = on; break;
    case ID_SET_CHK_WEBDAV:    c->webdav_enabled = on; break;
    case ID_SET_CHK_WEBDAV_RO: c->webdav_readonly = on; break;
    case ID_SET_BTN_WEBDAV_BROWSE: rs_settings_browse_webdav(w, st); break;
    case ID_SET_CHK_SMARTCARD: c->smartcard_enabled = on; break;
    case ID_SET_CHK_LOG_OPEN:  c->log_auto_open_on_error = on; break;
    case ID_SET_CHK_LOG_VERB:  c->log_verbose = on; break;
    case IDOK:                 rs_settings_save(w, st); return false;
    case IDCANCEL:             (void)slit_gui_close(w); return false;
    default:                   break;  /* edits: slit wrote the buffer; describe again to show it */
    }
    return true;
}

static void rs_settings_on_close(slit_gui_win *w, void *user) {
    (void)w;
    rs_settings_dlg_state_t *st = (rs_settings_dlg_state_t *)user;
    st->win = nullptr;
    st->done = true;
}

static void rs_settings_path_in(const char *src, wchar_t *dst, int cap) {
    dst[0] = L'\0';
    if (src[0] != '\0') (void)MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap);
}

bool rs_win_settings_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_global_settings_t *inout_settings) {
    if (inout_settings == nullptr) return false;
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);

    rs_settings_dlg_state_t st = { .settings = inout_settings, .cur = *inout_settings };
    if ((unsigned)st.cur.hidpi_sync >= (unsigned)RS_HIDPI_SYNC_COUNT) st.cur.hidpi_sync = RS_HIDPI_SYNC_LOGICAL;
    if ((unsigned)st.cur.renderer >= (unsigned)RS_RENDERER_COUNT) st.cur.renderer = RS_RENDERER_AUTO;
    _snwprintf(st.fw, sizeof(st.fw) / sizeof(st.fw[0]), L"%u", (unsigned)st.cur.forced_width);
    _snwprintf(st.fh, sizeof(st.fh) / sizeof(st.fh[0]), L"%u", (unsigned)st.cur.forced_height);
    st.fw[7] = L'\0';
    st.fh[7] = L'\0';
    rs_settings_path_in(st.cur.download_dir, st.dl_dir, (int)(sizeof(st.dl_dir) / sizeof(st.dl_dir[0])));
    rs_settings_path_in(st.cur.webdav_share_dir, st.webdav_dir,
                        (int)(sizeof(st.webdav_dir) / sizeof(st.webdav_dir[0])));

    slit_gui_desc d = {
        .kind = SLIT_GUI_PANEL,
        .title = L"RubraSpice - Global Settings",
        .describe = rs_settings_describe,
        .on_event = rs_settings_on_event,
        .on_close = rs_settings_on_close,
        .user = &st,
        .owner = owner,
        .flags = SLIT_GUI_UNICODE_GLYPHS | SLIT_GUI_TIGHT | SLIT_GUI_HIDDEN,
        .width_dip = 540,
        .height_dip = 680,
        .edit_lines = 1,
    };
    if (slit_gui_create(&d, &st.win) != SLIT_GUI_OK || st.win == nullptr) return false;
    HWND dlg = slit_gui_hwnd(st.win);
    rs_win_apply_window_icon(dlg, hinst);

    /* Centre on the owner, kept inside the owner's monitor work area. */
    RECT or = { 0 }, wr = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or) && GetWindowRect(dlg, &wr)) {
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        int x = or.left + ((or.right - or.left) - w) / 2;
        int y = or.top + ((or.bottom - or.top) - h) / 2;
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT *a = &mi.rcWork;
            if (x + w > a->right) x = a->right - w;
            if (y + h > a->bottom) y = a->bottom - h;
            if (x < a->left) x = a->left;
            if (y < a->top) y = a->top;
        }
        SetWindowPos(dlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    (void)slit_gui_show(st.win);

    /* Modal: the owner is disabled until the window closes. No IsDialogMessage: slit handles its keys. */
    if (owner != nullptr && IsWindow(owner)) EnableWindow(owner, FALSE);
    while (!st.done) {
        MSG msg = { 0 };
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (owner != nullptr && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    /* The loop ended without the window closing (the app quits). slit_gui_close only posts, and `st`,
     * which the window uses, ends here. */
    if (st.win != nullptr) DestroyWindow(slit_gui_hwnd(st.win));
    return st.accepted;
}

#endif /* _WIN32 */
