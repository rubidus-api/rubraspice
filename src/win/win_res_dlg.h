/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_RES_DLG_H
#define RUBRASPICE_WIN_RES_DLG_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "rs_settings.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RS_RES_ACT_APPLY    = 0,
    RS_RES_ACT_CAD      = 1,
    RS_RES_ACT_INFO     = 2,
    RS_RES_ACT_MESSAGES = 3,
    RS_RES_ACT_SETTINGS = 4,
    RS_RES_ACT_USB      = 5,
    RS_RES_ACT_RECEIVED = 6,
} rs_res_action_t;

typedef struct {
    uint32_t        guest_w;
    uint32_t        guest_h;
    int             client_w;
    int             client_h;
    int             host_dpi;
    rs_scale_mode_t scale_mode;
    rs_hidpi_sync_t hidpi_sync;
    bool            force_resolution;
    uint32_t        forced_width;
    uint32_t        forced_height;
    bool            fullscreen;
    uint32_t        active_monitors;
    uint32_t        max_monitors;
    uint32_t        desired_monitors;
    bool            one_window;        /* guest monitors: one window that switches, or one window each */
    uint32_t        view_mon;          /* one window: the monitor it shows (0-based) */
    rs_res_action_t action;
} rs_res_dlg_state_t;

bool rs_win_res_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_res_dlg_state_t *inout_state);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_RES_DLG_H */
