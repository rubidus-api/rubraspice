/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

int rs_win_app_run(HINSTANCE hInstance) {
    INITCOMMONCONTROLSEX icc = {
        .dwSize = sizeof(icc),
        .dwICC = ICC_BAR_CLASSES | ICC_WIN95_CLASSES,
    };
    (void)InitCommonControlsEx(&icc);

    rs_win_log_init();
    rs_win_app_t app = { 0 };
    app.hinst = hInstance;
    app.alloc = proven_heap_allocator();
    rs_init_ini_path(&app);
    rs_load_config_from_disk(&app);
    app.selected_idx = app.profiles.count > 0u ? 0 : -1;
    rs_load_editor_from_selected(&app);

    slit_gui_desc desc = {
        .kind = SLIT_GUI_PANEL,
        .title = L"RubraSpice - Connections",
        .describe = rs_conn_describe,
        .on_event = rs_conn_on_event,
        .on_close = rs_conn_on_close,
        .user = &app,
        .flags = SLIT_GUI_UNICODE_GLYPHS | SLIT_GUI_TIGHT,
        .width_dip = 540,
        /* The details, then one 26 DIP row per saved connection (up to 10; more scroll). */
        .height_dip = 350 + 26 * (int)(app.profiles.count < 1u ? 1u : (app.profiles.count > 10u ? 10u : app.profiles.count)),
        .edit_lines = 1,
    };
    if (slit_gui_create(&desc, &app.conn_win) != SLIT_GUI_OK || app.conn_win == nullptr) {
        rs_win_log_shutdown();
        return 1;
    }
    wchar_t title[64];
    rs_win_title_with_version(title, 64u, L"Connections");
    SetWindowTextW(slit_gui_hwnd(app.conn_win), title);
    rs_win_apply_window_icon(slit_gui_hwnd(app.conn_win), hInstance);

    MSG msg = { 0 };
    for (;;) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) break;
        if (gm < 0) {
            msg.wParam = 1u;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.viewer != nullptr) {
        rs_viewer_close_to_list_ex(app.viewer, false);
    }
    rs_win_info_close();
    rs_win_guest_help_close();
    rs_win_log_close_window();
    rs_win_log_shutdown();
    return (int)msg.wParam;
}

#endif /* _WIN32 */
