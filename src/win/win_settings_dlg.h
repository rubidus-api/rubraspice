/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SETTINGS_DLG_H
#define RUBRASPICE_WIN_SETTINGS_DLG_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "rs_settings.h"

#include <stdbool.h>

bool rs_win_settings_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_global_settings_t *inout_settings);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SETTINGS_DLG_H */
