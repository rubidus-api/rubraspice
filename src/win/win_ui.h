/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_UI_H
#define RUBRASPICE_WIN_UI_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef struct rs_win_app rs_win_app_t;

int rs_win_app_run(HINSTANCE hInstance);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_UI_H */
