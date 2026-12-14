/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_MODAL_H
#define RUBRASPICE_WIN_MODAL_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>

void rs_win_modal_run(HWND dlg, HWND owner, const bool *done_flag);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_MODAL_H */
