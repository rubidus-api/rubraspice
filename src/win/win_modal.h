/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_MODAL_H
#define RUBRASPICE_WIN_MODAL_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

/* Questions and messages in the app's own look, light or dark (R3.23). `style` is SLIT_GUI_NORMAL,
 * _WARN or _ERROR and colours the first line. If the window cannot be made, a message box is used. */
void rs_win_tell(HWND owner, const wchar_t *title, const wchar_t *text, int style);
/* Yes or No; true for Yes. With `no_first` No has the focus and Esc does nothing, else Esc is No. */
bool rs_win_ask_yes_no(HWND owner, const wchar_t *title, const wchar_t *text, bool no_first);

void rs_win_modal_run(HWND dlg, HWND owner, const bool *done_flag);

bool rs_win_parse_u32_strict(
    const wchar_t *s,
    uint32_t min_val,
    uint32_t max_val,
    uint32_t *out_val);

int rs_win_get_dpi(HWND hwnd);

/* "RubraSpice 0.2.22 - <what>" (or without the dash when what is null): window titles and
 * the help window's first line show the version, read from rs_version_string() only. */
void rs_win_title_with_version(wchar_t *out, size_t cap, const wchar_t *what);

/* The UsbDk download guide: steps, a link that opens the browser and a Copy button. RubraSpice
 * never downloads or runs the installer itself (the user does; Store policy, owner 2026-12-18). */
extern const wchar_t k_rs_usbdk_msi_url[];
extern const wchar_t k_rs_usbdk_url[];
void rs_win_show_usbdk_guide(HWND owner);
int rs_win_scale_px(int px96, int dpi);
HFONT rs_win_create_ui_font_pt(int dpi, int point_size, bool monospace);
HFONT rs_win_create_ui_font(int dpi, bool monospace);
void rs_win_adjust_window_size(
    int client_w,
    int client_h,
    DWORD style,
    DWORD ex_style,
    int dpi,
    int *out_w,
    int *out_h);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_MODAL_H */
