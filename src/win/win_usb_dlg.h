/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_USB_DLG_H
#define RUBRASPICE_WIN_USB_DLG_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "win_session.h"

void rs_win_usb_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_USB_DLG_H */
