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
    static rs_win_app_t app;   /* large (kept config sections): not on the stack */
    memset(&app, 0, sizeof(app));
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
        .width_dip = 612,          /* a list row, its ▲ ▼ ✕ and the margins */
        /* The details, then one 26 DIP row per saved connection (up to 10; more scroll). */
        .height_dip = 350 + 26 * (int)(rs_conn_row_count(&app) < 1u ? 1u : (rs_conn_row_count(&app) > 10u ? 10u : rs_conn_row_count(&app))),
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
    if (app.cfg_unread) {
        wchar_t msgt[400];
        _snwprintf(msgt, 400u,
                   L"rubraspice.ini could not be read: %ls.\n\n"
                   L"RubraSpice starts without its saved connections and settings, and will not save "
                   L"changes until the file is fixed or moved away, so the file is not overwritten.",
                   app.cfg_problem);
        msgt[399] = L'\0';
        (void)MessageBoxW(slit_gui_hwnd(app.conn_win), msgt, title, MB_OK | MB_ICONWARNING);
    }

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
        rs_config_show_notice(&app);
    }

    if (app.viewer != nullptr) {
        rs_viewer_close_to_list_ex(app.viewer, false);
    }
    rs_win_info_close();
    rs_win_guest_help_close();
    rs_win_log_close_window();
    rs_config_show_notice(&app);   /* a save at exit that failed */
    rs_config_keep_clear(&app.cfg_keep, app.alloc);
    proven_u8str_destroy(app.alloc, &app.cfg_text);
    rs_win_log_shutdown();
    return (int)msg.wParam;
}

#endif /* _WIN32 */
