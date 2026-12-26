/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_UI_INTERNAL_H
#define RUBRASPICE_WIN_UI_INTERNAL_H

#ifdef _WIN32

#include "win_ui.h"
#include "win_d3d11.h"
#include "win_guest_help.h"
#include "win_info.h"
#include "win_log.h"
#include "win_modal.h"
#include "win_resources.h"
#include "win_res_dlg.h"
#include "win_session.h"
#include "win_settings_dlg.h"
#include "win_usb_dlg.h"

#include "proven.h"
#include "rs_inputs.h"
#include "rs_profiles.h"
#include "rs_settings.h"
#include "rs_webdav.h"

#include "slit_gui.h"

#include <commctrl.h>
#include <commdlg.h>
#include <cderr.h>
#include <shellapi.h>
#include <shlobj.h>

enum {
    ID_CONN_ROW_BASE         = 1000,
    ID_CONN_ROW_DEL_BASE     = 1500,   /* the \u2715 after each row, index = profile */
    ID_CONN_ROW_UP_BASE      = 1700,   /* \u25b2 and \u25bc: move the row one place, index = profile */
    ID_CONN_ROW_DOWN_BASE    = 1800,
    ID_CONN_KEPT_DEL_BASE    = 1600,   /* the \u2715 after a kept (unreadable) section, index = section */
    ID_CONN_EDIT_NAME        = 2001,
    ID_CONN_EDIT_HOST        = 2002,
    ID_CONN_EDIT_PORT        = 2003,
    ID_CONN_CHK_TLS          = 2004,
    ID_CONN_EDIT_CA          = 2005,
    ID_CONN_BTN_BROWSE       = 2006,
    ID_CONN_BTN_CONN         = 2010,
    ID_CONN_BTN_SAVE         = 2011,
    ID_CONN_BTN_NEW          = 2012,
    ID_CONN_BTN_DEL          = 2013,
    ID_CONN_BTN_SETTINGS     = 2014,
    ID_CONN_BTN_LOG          = 2015,
    ID_CONN_BTN_WG_IMPORT    = 2016,
    ID_CONN_BTN_WG_REMOVE    = 2017,
    ID_CONN_BTN_WG_PASSWORD  = 2018,
    ID_CONN_BTN_DUP          = 2019,

    ID_TB_PIN                = 3001,
    ID_TB_FIT                = 3002,
    ID_TB_KEY                = 3003,
    ID_TB_CLIP               = 3004,
    ID_TB_DISCONNECT         = 3005,
    ID_TB_RES                = 3006,
    ID_TB_UP                 = 3007,
    ID_TB_SHARE              = 3008,
    ID_TB_FULL               = 3009,
    ID_TB_LOG                = 3010,
    ID_TB_HELP               = 3011,   /* in the M menu as Help: Guest Setup */
    ID_TB_SIZE               = 3012,
    ID_TB_MENU               = 3013,
    ID_TB_TOPMOST            = 3014,   /* M menu: Always on Top */
    ID_TB_FIT_MODE_BASE      = 3020,   /* Fit menu: + rs_scale_mode_t */
    ID_TB_FIT_FIXED          = 3030,   /* Fit menu: a fixed guest resolution (the Res. dialog) */
    ID_TB_FIT_KEEP_ASPECT    = 3031,   /* Fit menu: window resizing keeps the guest aspect ratio */

    ID_SYS_INFO              = 0x0010,
    ID_SYS_MESSAGES          = 0x0020,
    ID_SYS_SETTINGS          = 0x0030,
    ID_SYS_FULLSCREEN        = 0x0040,
    ID_SYS_CAD               = 0x0050,
    ID_SYS_CANCEL_XFER       = 0x0060,
    ID_SYS_USB               = 0x0070,
    ID_SYS_RECEIVED          = 0x0080,
    ID_SYS_GUEST_HELP        = 0x0090,
    ID_SYS_REDRAW            = 0x00A0,

    RS_D3D_RESETS_MAX        = 8,
    IDT_TB_AUTOHIDE          = 1,
    IDT_AUTO_RESIZE          = 2,
    IDT_REPRESENT            = 3,   /* the picture was not shown (monitor off, locked): present again once visible */
    IDT_BLANK                = 4,   /* the guest made a new screen and drew nothing: look again */
    IDT_REDRAW               = 5,   /* Redraw Guest Screen: set the guest resolution back */
    RS_BLANK_NOTE_MS         = 1500,
    RS_REDRAW_BACK_MS        = 1500,

    WM_APP_TOGGLE_CAPTURE    = (WM_APP + 10),
    WM_APP_TOGGLE_FULLSCREEN = (WM_APP + 11),
    WM_APP_SEND_CAD          = (WM_APP + 12),
    WM_APP_TB_HANDLE_CLOSE   = (WM_APP + 13),   /* close the bar the handle opened */
    WM_APP_CLOSE_PENDING     = (WM_APP + 14),   /* close now: it was asked while a dialog or menu was open */
};

typedef struct rs_viewer_win rs_viewer_win_t;

struct rs_win_app {
    HINSTANCE            hinst;
    proven_allocator_t   alloc;
    wchar_t              ini_path[1024];
    rs_profile_list_t    profiles;
    rs_global_settings_t settings;
    rs_config_keep_t     cfg_keep;        /* profile sections this version cannot read: listed grey (R3.14) */
    proven_u8str_t       cfg_text;        /* the file's bytes as last read or written: a save edits them */
    bool                 cfg_exists;      /* there is a file: false writes every setting the first time */
    bool                 cfg_unread;      /* the file exists but was not read: saving is refused */
    bool                 cfg_unread_logged;
    wchar_t              cfg_problem[200];
    DWORD                cfg_fail_shown;  /* the save failure last shown in a message box (0: none) */
    bool                 cfg_notice_pending;
    wchar_t              cfg_notice[400];
    rs_clipboard_mode_t  last_active_clip_mode;
    int                  selected_idx;

    wchar_t              edit_name[RS_PROFILE_NAME_CAP];
    wchar_t              edit_host[RS_PROFILE_HOST_CAP];
    wchar_t              edit_port[16];
    wchar_t              edit_ca[RS_PROFILE_CA_CAP];
    bool                 edit_tls;
    char                 edit_wg[RS_PROFILE_WG_CAP];   /* password-sealed WireGuard .conf (D14); empty: none */
    wchar_t              edit_wg_summary[200];

    slit_gui_win        *conn_win;
    rs_viewer_win_t     *viewer;
};

typedef struct {
    rs_viewer_win_t *parent;
    uint32_t         mon_idx;
    uint8_t          display_id;
    HWND             hwnd;
    rs_win_d3d11_t  *d3d;
    bool             d3d_failed;
    uint8_t          d3d_resets;      /* lost devices recreated; past RS_D3D_RESETS_MAX: GDI */
    int              wheel_rest;      /* rs_wheel_steps */
    uint32_t         last_w;
    uint32_t         last_h;
    bool             closing_programmatic;
} rs_sub_viewer_t;

struct rs_viewer_win {
    rs_win_app_t        *app;
    wchar_t              prof_name[RS_PROFILE_NAME_CAP];
    HWND                 hwnd;
    HWND                 canvas_hwnd;
    HWND                 tb_hwnd;
    HWND                 tb_tooltip;
    slit_gui_win        *tb_slit;
    rs_win_session_t    *sess;
    rs_win_d3d11_t      *d3d;
    bool                 d3d_failed;
    uint8_t              d3d_resets;    /* lost devices recreated; past RS_D3D_RESETS_MAX: GDI */
    HPOWERNOTIFY         power_note;    /* monitor on/off notices (GUID_CONSOLE_DISPLAY_STATE) */
    bool                 occluded_logged;
    int                  last_head;     /* rs_head_state_t last logged; -1 before the first */
    uint32_t             view_mon;      /* one-window mode: the guest monitor this window shows (0-based) */
    ULONGLONG            blank_since;   /* GetTickCount64 when the guest's new screen was seen blank; 0: not blank */
    bool                 blank_logged;
    uint32_t             keeps_seen;    /* rs_win_session_primary_keeps already handled */
    uint32_t             redraw_w, redraw_h;   /* Redraw Guest Screen: the size to go back to; 0: idle */

    bool                 tb_pinned;
    bool                 topmost;           /* Always on Top (M menu), for this session */
    bool                 tb_floating_vis;
    /* The toolbar handle (R3.9, win_viewer_handle.c): a box on an edge that opens the bar there. */
    HWND                 note_hwnd;         /* win_viewer_note.c; null = no note */
    HWND                 tb_handle;
    bool                 tb_by_handle;      /* the visible floating bar was opened by the handle */
    bool                 tb_vertical;       /* the bar is one column (handle on the left or right) */
    bool                 tb_swallow_up;     /* the tap that closed the bar: keep its release from the guest */
    bool                 th_down, th_drag;  /* handle press and drag */
    POINT                th_press;          /* screen point of the press */
    RECT                 th_start;          /* the handle's client rect at the press */
    RECT                 tb_vis;            /* the bar's visible part, client px (set by its layout) */
    RECT                 tb_key_rect;
    RECT                 tb_clip_rect;
    RECT                 tb_share_rect;
    wchar_t              tb_clip_tip[256];
    wchar_t              tb_share_tip[320];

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

    int                  wheel_rest;        /* rs_wheel_steps */
    bool                 have_last_pt;
    POINT                last_pt;
    bool                 raw_mouse_registered;
    bool                 cursor_clipped;
    HBRUSH               bg_brush;
    HFONT                status_font;
    rs_sub_viewer_t      sub_views[RS_WIN_MAX_MONITORS - 1u];
};

/* win_config.c */
bool rs_wide_to_utf8(const wchar_t *ws, char *out, size_t cap);
void rs_utf8_to_wide(const char *s, wchar_t *out, size_t cap);
bool rs_build_localappdata_path(const wchar_t *leaf, wchar_t *out, size_t cap);
void rs_init_ini_path(rs_win_app_t *app);
void rs_load_config_from_disk(rs_win_app_t *app);
bool rs_save_config_to_disk(rs_win_app_t *app);
/* Shows a save failure that rs_save_config_to_disk queued (it never opens a box itself, so it
 * can be called from any window procedure); called from the message loop. */
void rs_config_show_notice(rs_win_app_t *app);
bool rs_resolve_downloads_dir(const rs_win_app_t *app, wchar_t *out_dir, size_t cap);

/* win_pw_dlg.c. With out_tunnel_pw_utf8 non-null the dialog also asks the tunnel password
 * (required, 1..256 UTF-8 bytes, D14). */
bool rs_prompt_password_modal(
    HINSTANCE hinst,
    HWND owner,
    const wchar_t *host_label,
    char *out_tunnel_pw_utf8,
    size_t tunnel_pw_cap,
    char *out_user_utf8,
    size_t user_cap,
    char *out_pw_utf8,
    size_t pw_cap,
    bool *out_prefer_sasl);
/* The password that seals an imported .conf, typed twice; false on Cancel. */
bool rs_prompt_new_tunnel_password(HINSTANCE hinst, HWND owner, char *out_pw_utf8, size_t pw_cap);
/* Asks the current password and a new one twice and re-seals `sealed` into out_sealed (the
 * dialog stays open on a wrong current password); false on Cancel. */
bool rs_prompt_change_tunnel_password(HINSTANCE hinst, HWND owner, proven_allocator_t alloc, const char *sealed,
                                      char *out_sealed, size_t cap);

/* win_clipboard.c */
void rs_viewer_handle_clipboard_update(rs_viewer_win_t *vw);
void rs_viewer_apply_guest_clipboard(rs_viewer_win_t *vw);

/* win_viewer_toolbar.c */
extern const wchar_t k_key_tooltip[];
extern const wchar_t k_full_tooltip[];
extern const wchar_t k_help_tooltip[];
extern const wchar_t k_disconnect_tooltip[];
extern const wchar_t k_size_tooltip[];
extern const wchar_t k_menu_tooltip[];
extern const wchar_t k_fit_tooltip[];
void rs_tb_sync_tooltips(rs_viewer_win_t *vw);
void rs_tb_refresh_share_tip(rs_viewer_win_t *vw);
rs_share_state_t rs_viewer_share_state(rs_viewer_win_t *vw, bool *out_reconnect);
/* win_viewer.c: the window around the guest screen (toolbar Size, R3.11). */
void rs_viewer_size_to_guest(rs_viewer_win_t *vw);
/* Keep Aspect Ratio: true when WM_SIZING should keep the guest's shape now. */
bool rs_viewer_keep_aspect_active(rs_viewer_win_t *vw);
/* Gives the window the guest's aspect ratio, keeping its width (Keep Aspect Ratio turned on). */
void rs_viewer_snap_to_aspect(rs_viewer_win_t *vw);
/* The toolbar Fit menu: sets, saves and applies the screen mode (Auto-Resize asks the guest at once). */
/* A fixed guest resolution (Res.) stays on for every mode but Auto-Resize, which turns it off. */
void rs_viewer_set_scale_mode(rs_viewer_win_t *vw, rs_scale_mode_t mode);
/* Always on Top from vw->topmost (also after leaving Fullscreen). */
void rs_viewer_apply_topmost(rs_viewer_win_t *vw);

/* win_viewer_note.c: a strip over the bottom of the picture that says why a video stands still. */
void rs_viewer_note_video(rs_viewer_win_t *vw, uint8_t codec);
void rs_viewer_note_close(rs_viewer_win_t *vw);
void rs_viewer_layout_note(rs_viewer_win_t *vw);

/* win_viewer_handle.c */
bool rs_viewer_handle_register(HINSTANCE hinst);
void rs_viewer_handle_create(rs_viewer_win_t *vw);
void rs_viewer_layout_handle(rs_viewer_win_t *vw);   /* show, hide and place it; after the bar's layout */
void rs_viewer_handle_open_bar(rs_viewer_win_t *vw, bool open);
int rs_viewer_top_inset(const rs_viewer_win_t *vw);
/* The toolbar's visible band height, how far its window sits above the client top, and the
 * window's full height (pixels); any pointer may be null. */
void rs_viewer_toolbar_band(const rs_viewer_win_t *vw, int *out_offset, int *out_band, int *out_height);
void rs_viewer_layout_toolbar(rs_viewer_win_t *vw);
void rs_tb_describe(slit_gui_win *w, void *user);
bool rs_tb_on_event(slit_gui_win *w, const slit_gui_event *e, void *user);
LRESULT CALLBACK rs_tb_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

/* win_viewer_input.c */
void rs_viewer_sync_kbd_hook(rs_viewer_win_t *vw);
void rs_viewer_clear_kbd_hook(rs_viewer_win_t *vw);
void rs_viewer_detach_host_ime(HWND hwnd);
void rs_viewer_send_ctrl_alt_del(rs_viewer_win_t *vw);
void rs_viewer_sync_mouse_capture(rs_viewer_win_t *vw);
void rs_viewer_release_capture(rs_viewer_win_t *vw);
void rs_viewer_update_capture(rs_viewer_win_t *vw, bool enable);
/* Mouse button, wheel and key messages of the main and the sub windows, sent to the guest. A pressed
 * button captures the mouse, so its release arrives also outside the window. */
void rs_viewer_send_button(rs_viewer_win_t *vw, HWND hwnd, UINT msg, WPARAM wp);
void rs_viewer_send_wheel(rs_viewer_win_t *vw, int *rest, WPARAM wp);
void rs_viewer_send_key(rs_viewer_win_t *vw, bool down, WPARAM wp, LPARAM lp);
void rs_viewer_fill_bars(HDC hdc, HBRUSH bg, int cw, int ch, const RECT *dst);
void rs_viewer_send_release_all(rs_viewer_win_t *vw);
void rs_viewer_forward_mouse_move(rs_viewer_win_t *vw, int cx, int cy);
void rs_viewer_handle_raw_input(rs_viewer_win_t *vw, LPARAM lp);

/* win_viewer_sub.c */
void rs_sub_viewers_sync(rs_viewer_win_t *vw);
void rs_sub_viewers_invalidate(rs_viewer_win_t *vw, WPARAM wp);
void rs_sub_viewers_close_all(rs_viewer_win_t *vw);
void rs_viewer_request_monitor_count(rs_viewer_win_t *vw, uint32_t desired_count);

/* win_viewer.c */
rs_viewport_layout_t rs_viewer_layout_calc(
    const rs_viewer_win_t *vw,
    int cw,
    int ch,
    uint32_t gw,
    uint32_t gh);
const char *rs_viewer_renderer_name(const rs_viewer_win_t *vw);
void rs_viewer_sync_scrollbars(rs_viewer_win_t *vw);
/* The guest monitor the main window shows: 0, or in one-window mode (monitors_one_window) the
 * one picked in Res. while it is on. */
uint32_t rs_viewer_shown_monitor(const rs_viewer_win_t *vw);
/* The size of that monitor; false before the guest has a screen. */
bool rs_viewer_guest_size(const rs_viewer_win_t *vw, uint32_t *w, uint32_t *h);
/* The SPICE Inputs display id of that monitor (0 for the first). */
uint8_t rs_viewer_shown_display_id(const rs_viewer_win_t *vw);
void rs_viewer_sync_info_ctx(const rs_viewer_win_t *vw);
/* Frees `vw`, unless a dialog or menu of it is open (rs_viewer_modal_enter): then once it is closed. */
void rs_viewer_close_to_list_ex(rs_viewer_win_t *vw, bool show_list);
/* Around everything that runs a message loop while `vw` is in use. leave: false when the viewer is
 * closing; `vw` stays valid until the caller is back in the main message loop. */
void rs_viewer_modal_enter(rs_viewer_win_t *vw);
[[nodiscard]] bool rs_viewer_modal_leave(rs_viewer_win_t *vw);
void rs_viewer_close_to_list(rs_viewer_win_t *vw);
bool rs_viewer_do_upload(rs_viewer_win_t *vw);
bool rs_viewer_do_share(rs_viewer_win_t *vw);
bool rs_viewer_open_received_dir(rs_viewer_win_t *vw);
bool rs_viewer_open_res_dialog(rs_viewer_win_t *vw);
bool rs_win_viewer_open(
    rs_win_app_t *app,
    const rs_profile_t *prof,
    proven_u8str_view_t username_utf8,
    proven_u8str_view_t password_utf8,
    proven_u8str_view_t tunnel_pw_utf8,      /* empty unless the profile has a tunnel (D14) */
    rs_spice_auth_mode_t auth_mode);

/* win_conn_panel.c */
void rs_load_editor_from_selected(rs_win_app_t *app);
size_t rs_conn_row_count(const rs_win_app_t *app);   /* profiles plus kept sections */
void rs_conn_describe(slit_gui_win *w, void *user);
bool rs_conn_on_event(slit_gui_win *w, const slit_gui_event *e, void *user);
void rs_conn_on_close(slit_gui_win *w, void *user);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_UI_INTERNAL_H */
