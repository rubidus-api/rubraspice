/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SESSION_H
#define RUBRASPICE_WIN_SESSION_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "proven.h"
#include "rs_display.h"
#include "rs_inputs.h"
#include "rs_profiles.h"
#include "rs_sasl.h"
#include "rs_settings.h"
#include "rs_vdagent.h"
#include "win_usbdk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    WM_APP_FRAME_READY      = (WM_APP + 1),
    WM_APP_CURSOR_READY     = (WM_APP + 2),
    WM_APP_SESSION_STATE    = (WM_APP + 3),
    WM_APP_CLIPBOARD_DATA   = (WM_APP + 4),
    WM_APP_XFER_UPDATE      = (WM_APP + 5),
    WM_APP_XFER_ASK         = (WM_APP + 6),
    WM_APP_MONITORS_CHANGED = (WM_APP + 7),
    WM_APP_MOUSE_MODE       = (WM_APP + 8),
    WM_APP_VIDEO_STUCK      = (WM_APP + 9),   /* wparam: a codec this PC cannot decode and the server keeps sending */
};

#define RS_WIN_MAX_MONITORS  4u
#define RS_WIN_MAX_USB_SLOTS 4u

typedef struct {
    bool     active;
    uint8_t  display_id; /* SPICE Inputs display_id */
    uint32_t width;
    uint32_t height;
    int32_t  x;
    int32_t  y;
} rs_win_monitor_info_t;

typedef enum {
    RS_SESS_CONNECTING   = 0,
    RS_SESS_CONNECTED    = 1,
    RS_SESS_DISCONNECTED = 2,
    RS_SESS_ERROR        = 3,
} rs_win_session_phase_t;

typedef enum {
    RS_INP_CMD_KEY_DOWN = 1,
    RS_INP_CMD_KEY_UP,
    RS_INP_CMD_KEY_MODIFIERS,
    RS_INP_CMD_MOUSE_POS,
    RS_INP_CMD_MOUSE_MOTION,
    RS_INP_CMD_MOUSE_PRESS,
    RS_INP_CMD_MOUSE_RELEASE,
    RS_INP_CMD_CTRL_ALT_DEL,
    RS_INP_CMD_RELEASE_ALL,
} rs_win_input_cmd_kind_t;

typedef struct {
    rs_win_input_cmd_kind_t kind;
    uint32_t                u1;      /* scancode / modifiers / x / buttons / button */
    uint32_t                u2;      /* y / buttons */
    int32_t                 dx;
    int32_t                 dy;
    uint8_t                 u8;      /* display_id or button */
} rs_win_input_cmd_t;

typedef struct {
    uint32_t id;
    uint64_t bytes_total;
    char     filename[RS_PROFILE_CA_CAP];
} rs_win_dl_prompt_t;

typedef struct {
    bool     active;
    bool     is_upload;
    uint32_t id;
    char     filename[RS_PROFILE_CA_CAP];
    uint64_t bytes_done;
    uint64_t bytes_total;
    char     last_status[160];
} rs_win_xfer_info_t;

typedef struct {
    char                   host[RS_PROFILE_HOST_CAP];
    uint16_t               port;
    bool                   use_tls;
    char                   auth_mech[32];
    uint32_t               auth_ssf;
    uint32_t               session_id;
    uint64_t               uptime_ms;
    rs_win_session_phase_t phase;

    uint32_t               guest_w;
    uint32_t               guest_h;
    uint32_t               monitor_count;
    uint32_t               max_monitors;
    bool                   abs_mouse;

    bool                   main_connected;
    bool                   disp_connected;
    bool                   cur_connected;
    bool                   inp_connected;
    bool                   pb_connected;
    bool                   rec_connected;
    bool                   webdav_connected;
    bool                   scard_connected;
    bool                   vdagent_connected;
    uint32_t               vdagent_peer_caps;
    bool                   srv_chan_known;  /* server channel list received */
    uint32_t               srv_chan_mask;   /* bit per channel type the server offers */
    uint32_t               video_dec_mask;   /* MF decoders on this PC (RS_VIDEO_BIT) */
    uint32_t               video_dropped;    /* codecs dropped after decode failures */
    int                    video_verdict;    /* rs_video_verdict_t */
    uint8_t                video_pref_first; /* first codec asked for, 0 = no preference sent */

    uint64_t               main_rx_bytes;
    uint64_t               main_tx_bytes;
    uint64_t               disp_rx_bytes;
    uint64_t               disp_tx_bytes;
    uint64_t               cur_rx_bytes;
    uint64_t               cur_tx_bytes;
    uint64_t               inp_rx_bytes;
    uint64_t               inp_tx_bytes;
    uint64_t               pb_rx_bytes;
    uint64_t               pb_tx_bytes;
    uint64_t               rec_rx_bytes;
    uint64_t               rec_tx_bytes;
    uint64_t               webdav_rx_bytes;
    uint64_t               webdav_tx_bytes;
    uint64_t               scard_rx_bytes;
    uint64_t               scard_tx_bytes;
    uint32_t               webdav_reqs;
    uint32_t               scard_readers;
    uint32_t               usb_slot_count;
    uint32_t               usb_attached_count;
    uint64_t               usb_rx_bytes;
    uint64_t               usb_tx_bytes;
    uint64_t               total_rx_bytes;
    uint64_t               total_tx_bytes;
    uint64_t               total_rx_msgs;
    uint64_t               total_tx_msgs;

    bool                   pb_active;
    uint16_t               pb_mode;
    uint32_t               pb_freq;
    uint32_t               pb_channels;
    bool                   pb_muted;
    bool                   rec_active;
    uint16_t               rec_mode;
    uint32_t               rec_freq;
    uint32_t               rec_channels;
    bool                   rec_muted;

    rs_display_stats_t     disp_stats;
    uint32_t               surface_count;
    size_t                 cache_items;
    size_t                 cache_bytes;
    size_t                 cache_max_bytes;
    uint8_t                preferred_compression;

    rs_win_xfer_info_t     xfer;
    char                   tunnel[224];   /* "none (direct)" or the WireGuard state; no key, no endpoint */
} rs_win_session_info_t;

typedef struct rs_win_session rs_win_session_t;
struct rs_win_d3d11;

proven_err_t rs_win_session_start(
    HWND notify_hwnd,
    const rs_profile_t *profile,
    proven_u8str_view_t username_utf8,
    proven_u8str_view_t password_utf8,
    proven_u8str_view_t tunnel_pw_utf8,      /* opens wg_conf_sealed once, then wiped (D14) */
    rs_spice_auth_mode_t auth_mode,
    bool allow_insecure_plaintext,
    const rs_global_settings_t *settings,
    rs_win_session_t **out_sess);

void rs_win_session_stop(rs_win_session_t *sess);

void rs_win_session_update_settings(rs_win_session_t *sess, const rs_global_settings_t *settings);
void rs_win_session_enqueue_input(rs_win_session_t *sess, const rs_win_input_cmd_t *cmd);

void rs_win_session_send_monitors_config(rs_win_session_t *sess, uint32_t width, uint32_t height);
void rs_win_session_send_monitors_config_multi(
    rs_win_session_t *sess,
    const rs_vdagent_mon_cfg_t *mons,
    size_t count);
void rs_win_session_set_host_clipboard_utf8(rs_win_session_t *sess, const char *utf8, size_t len);
void rs_win_session_clear_host_clipboard(rs_win_session_t *sess);
bool rs_win_session_take_guest_clipboard_utf8(rs_win_session_t *sess, char **out_utf8, size_t *out_len);
void rs_win_session_free_buf(rs_win_session_t *sess, void *ptr);

bool rs_win_session_upload_file(rs_win_session_t *sess, const wchar_t *file_path);
void rs_win_session_cancel_xfers(rs_win_session_t *sess);
bool rs_win_session_get_xfer_status(rs_win_session_t *sess, rs_win_xfer_info_t *out);
bool rs_win_session_peek_download_prompt(rs_win_session_t *sess, rs_win_dl_prompt_t *out);
void rs_win_session_respond_download_prompt(rs_win_session_t *sess, uint32_t id, bool accept);

bool rs_win_session_paint_surface(rs_win_session_t *sess, HDC hdc, RECT dst_rect);
bool rs_win_session_paint_surface_ex(
    rs_win_session_t *sess,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest);
bool rs_win_session_get_surface_size(rs_win_session_t *sess, uint32_t *out_w, uint32_t *out_h);
uint32_t rs_win_session_get_monitor_count(rs_win_session_t *sess, uint32_t *out_max_monitors);
bool rs_win_session_get_monitor_info(
    rs_win_session_t *sess,
    uint32_t mon_idx,
    rs_win_monitor_info_t *out);
bool rs_win_session_paint_monitor(
    rs_win_session_t *sess,
    uint32_t mon_idx,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest);
bool rs_win_session_present_monitor_d3d11(
    rs_win_session_t *sess,
    uint32_t mon_idx,
    struct rs_win_d3d11 *d3d,
    RECT src_rect,
    RECT dst_rect,
    int canvas_w,
    int canvas_h,
    bool crisp_nearest);
bool rs_win_session_has_frame(rs_win_session_t *sess);
/* What monitor `mon_idx` of the display channel shows (rs_display_head_state); RS_HEAD_SHOWN when
 * the guest uses one display channel per monitor. */
rs_head_state_t rs_win_session_head_state(rs_win_session_t *sess, uint32_t mon_idx);
/* The guest made its screen again and has drawn nothing on it yet (rs_display_primary_blank). */
bool rs_win_session_primary_blank(rs_win_session_t *sess);
/* How many times the guest made its screen again at the same size and the last picture was kept. */
uint32_t rs_win_session_primary_keeps(rs_win_session_t *sess);
/* The size of the guest's single screen, for Redraw Guest Screen; false with several monitors or none. */
bool rs_win_session_redraw_size(rs_win_session_t *sess, uint32_t *w, uint32_t *h);
/* The UI calls this when it receives WM_APP_FRAME_READY (wparam = 0 for the
 * primary display, else the extra display's channel id). It re-arms the
 * "frame ready" notice so the next frame posts again, even if the repaint it
 * schedules cannot draw yet (surface being recreated, window hidden). */
void rs_win_session_ack_frame(rs_win_session_t *sess, uint32_t channel_id);
rs_win_session_phase_t rs_win_session_get_status(
    rs_win_session_t *sess,
    wchar_t *out_msg,
    size_t msg_cap);
void rs_win_session_get_info(rs_win_session_t *sess, rs_win_session_info_t *out);
bool rs_win_session_sync_cursor(
    rs_win_session_t *sess,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible,
    uint32_t scale_dpi);
uint32_t rs_win_session_get_mouse_mode(rs_win_session_t *sess);
bool rs_win_session_is_abs_mouse(rs_win_session_t *sess);
bool rs_win_session_is_vdagent_connected(rs_win_session_t *sess);
bool rs_win_session_is_webdav_connected(rs_win_session_t *sess);
/* Folder and read-only flag the shared-folder channel was opened with.
 * Returns false (and empty values) when the channel is not up. */
bool rs_win_session_get_webdav_active(
    rs_win_session_t *sess, char *out_dir, size_t dir_cap, bool *out_readonly);

uint32_t rs_win_session_get_usb_slot_count(rs_win_session_t *sess);
bool rs_win_session_get_usb_slot_device(
    rs_win_session_t *sess,
    uint32_t slot_idx,
    bool *out_attached,
    rs_win_usb_dev_t *out_dev);
bool rs_win_session_usb_attach(
    rs_win_session_t *sess,
    uint32_t slot_idx,
    const rs_win_usb_dev_t *dev);
bool rs_win_session_usb_detach(rs_win_session_t *sess, uint32_t slot_idx);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SESSION_H */
