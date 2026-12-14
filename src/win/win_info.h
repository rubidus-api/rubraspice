/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_INFO_H
#define RUBRASPICE_WIN_INFO_H

#ifdef _WIN32

#include "win_session.h"
#include "rs_settings.h"

void rs_win_info_show(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess,
    const rs_global_settings_t *settings,
    rs_scale_mode_t scale_mode,
    int client_w,
    int client_h,
    int host_dpi,
    const char *renderer_name);

void rs_win_info_update_context(
    rs_win_session_t *sess,
    const rs_global_settings_t *settings,
    rs_scale_mode_t scale_mode,
    int client_w,
    int client_h,
    int host_dpi,
    const char *renderer_name);

void rs_win_info_close(void);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_INFO_H */
