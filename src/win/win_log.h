/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_LOG_H
#define RUBRASPICE_WIN_LOG_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void rs_win_log_init(void);
void rs_win_log_shutdown(void);

void rs_win_log_append_w(const wchar_t *level, const wchar_t *msg);
void rs_win_log_append_utf8(const char *level, const char *utf8_msg);
void rs_win_log_appendf_utf8(const char *level, const char *fmt, ...);

void rs_win_log_clear(void);
void rs_win_log_show(HINSTANCE hinst, HWND owner);
void rs_win_log_close_window(void);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_LOG_H */
