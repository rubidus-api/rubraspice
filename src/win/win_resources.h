/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_RESOURCES_H
#define RUBRASPICE_WIN_RESOURCES_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

#define RS_IDI_APP_ICON 1

static inline HICON rs_win_load_app_icon(HINSTANCE hinst, bool small_icon) {
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);
    int cx = GetSystemMetrics(small_icon ? SM_CXSMICON : SM_CXICON);
    int cy = GetSystemMetrics(small_icon ? SM_CYSMICON : SM_CYICON);
    return (HICON)LoadImageW(
        hinst, MAKEINTRESOURCEW(RS_IDI_APP_ICON), IMAGE_ICON,
        cx, cy, LR_DEFAULTCOLOR | LR_SHARED);
}

static inline void rs_win_apply_window_icon(HWND hwnd, HINSTANCE hinst) {
    if (hwnd == nullptr) return;
    HICON big = rs_win_load_app_icon(hinst, false);
    if (big != nullptr) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    HICON sm = rs_win_load_app_icon(hinst, true);
    if (sm != nullptr) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)sm);
}

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_RESOURCES_H */
