/* SPDX-License-Identifier: MIT */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "win_ui.h"

static void rs_enable_dpi_awareness(void) {
    typedef BOOL (WINAPI *rs_set_dpi_ctx_fn)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        FARPROC fp = GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fp != nullptr) {
            rs_set_dpi_ctx_fn fn = nullptr;
            memcpy(&fn, &fp, sizeof(fn));
            if (fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
        }
    }
    (void)SetProcessDPIAware();
}

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE hPrevInstance,
    PWSTR lpCmdLine,
    int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    rs_enable_dpi_awareness();
    return rs_win_app_run(hInstance);
}
