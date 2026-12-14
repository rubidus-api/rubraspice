/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_modal.h"

void rs_win_modal_run(HWND dlg, HWND owner, const bool *done_flag) {
    if (dlg == nullptr || done_flag == nullptr) return;

    if (owner != nullptr && IsWindow(owner)) {
        EnableWindow(owner, FALSE);
    }

    while (!(*done_flag) && IsWindow(dlg)) {
        MSG msg = { 0 };
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) {
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (owner != nullptr && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    if (IsWindow(dlg)) {
        DestroyWindow(dlg);
    }
}

#endif /* _WIN32 */
