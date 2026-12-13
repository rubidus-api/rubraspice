/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SESSION_H
#define RUBRASPICE_WIN_SESSION_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "proven.h"
#include "rs_inputs.h"
#include "rs_profiles.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    WM_APP_FRAME_READY   = (WM_APP + 1),
    WM_APP_CURSOR_READY  = (WM_APP + 2),
    WM_APP_SESSION_STATE = (WM_APP + 3),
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

typedef struct rs_win_session rs_win_session_t;

proven_err_t rs_win_session_start(
    HWND notify_hwnd,
    const rs_profile_t *profile,
    proven_u8str_view_t password_utf8,
    bool allow_insecure_plaintext,
    rs_win_session_t **out_sess);

void rs_win_session_stop(rs_win_session_t *sess);

void rs_win_session_enqueue_input(rs_win_session_t *sess, const rs_win_input_cmd_t *cmd);

bool rs_win_session_paint_surface(rs_win_session_t *sess, HDC hdc, RECT dst_rect);
bool rs_win_session_get_surface_size(rs_win_session_t *sess, uint32_t *out_w, uint32_t *out_h);
bool rs_win_session_has_frame(rs_win_session_t *sess);
rs_win_session_phase_t rs_win_session_get_status(
    rs_win_session_t *sess,
    wchar_t *out_msg,
    size_t msg_cap);
bool rs_win_session_sync_cursor(
    rs_win_session_t *sess,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible);
bool rs_win_session_is_abs_mouse(rs_win_session_t *sess);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SESSION_H */
