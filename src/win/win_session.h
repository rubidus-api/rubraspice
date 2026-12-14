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
#include "rs_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    WM_APP_FRAME_READY    = (WM_APP + 1),
    WM_APP_CURSOR_READY   = (WM_APP + 2),
    WM_APP_SESSION_STATE  = (WM_APP + 3),
    WM_APP_CLIPBOARD_DATA = (WM_APP + 4),
    WM_APP_XFER_UPDATE    = (WM_APP + 5),
    WM_APP_XFER_ASK       = (WM_APP + 6),
};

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
    uint32_t               session_id;
    uint64_t               uptime_ms;
    rs_win_session_phase_t phase;

    uint32_t               guest_w;
    uint32_t               guest_h;
    bool                   abs_mouse;

    bool                   main_connected;
    bool                   disp_connected;
    bool                   cur_connected;
    bool                   inp_connected;
    bool                   vdagent_connected;
    uint32_t               vdagent_peer_caps;

    uint64_t               main_rx_bytes;
    uint64_t               main_tx_bytes;
    uint64_t               disp_rx_bytes;
    uint64_t               disp_tx_bytes;
    uint64_t               cur_rx_bytes;
    uint64_t               cur_tx_bytes;
    uint64_t               inp_rx_bytes;
    uint64_t               inp_tx_bytes;
    uint64_t               total_rx_bytes;
    uint64_t               total_tx_bytes;
    uint64_t               total_rx_msgs;
    uint64_t               total_tx_msgs;

    rs_display_stats_t     disp_stats;
    uint32_t               surface_count;
    size_t                 cache_items;
    size_t                 cache_bytes;
    size_t                 cache_max_bytes;
    uint8_t                preferred_compression;

    rs_win_xfer_info_t     xfer;
} rs_win_session_info_t;

typedef struct rs_win_session rs_win_session_t;

proven_err_t rs_win_session_start(
    HWND notify_hwnd,
    const rs_profile_t *profile,
    proven_u8str_view_t password_utf8,
    bool allow_insecure_plaintext,
    const rs_global_settings_t *settings,
    rs_win_session_t **out_sess);

void rs_win_session_stop(rs_win_session_t *sess);

void rs_win_session_update_settings(rs_win_session_t *sess, const rs_global_settings_t *settings);
void rs_win_session_enqueue_input(rs_win_session_t *sess, const rs_win_input_cmd_t *cmd);

void rs_win_session_send_monitors_config(rs_win_session_t *sess, uint32_t width, uint32_t height);
void rs_win_session_set_host_clipboard_utf8(rs_win_session_t *sess, const char *utf8, size_t len);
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
bool rs_win_session_has_frame(rs_win_session_t *sess);
rs_win_session_phase_t rs_win_session_get_status(
    rs_win_session_t *sess,
    wchar_t *out_msg,
    size_t msg_cap);
void rs_win_session_get_info(rs_win_session_t *sess, rs_win_session_info_t *out);
bool rs_win_session_sync_cursor(
    rs_win_session_t *sess,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible);
bool rs_win_session_is_abs_mouse(rs_win_session_t *sess);
bool rs_win_session_is_vdagent_connected(rs_win_session_t *sess);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SESSION_H */
