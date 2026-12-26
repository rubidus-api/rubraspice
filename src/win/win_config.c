/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <stdio.h>
#include <wchar.h>

bool rs_wide_to_utf8(const wchar_t *ws, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return false;
    out[0] = '\0';
    if (ws == nullptr || ws[0] == L'\0') return true;
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, (int)cap, nullptr, nullptr);
    return n > 0;
}

void rs_utf8_to_wide(const char *s, wchar_t *out, size_t cap) {
    if (out == nullptr || cap == 0u) return;
    out[0] = L'\0';
    if (s == nullptr || s[0] == '\0') return;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)cap) <= 0) out[0] = L'\0';   /* too long: none, not a part */
}

bool rs_build_localappdata_path(const wchar_t *leaf, wchar_t *out, size_t cap) {
    if (out == nullptr || cap < 16u || leaf == nullptr) return false;
    out[0] = L'\0';
    wchar_t base[512] = { 0 };
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, 512u);
    if (n == 0u || n >= 512u) return false;
    wchar_t dir[544] = { 0 };
    int dn = _snwprintf(dir, 544u, L"%ls\\RubraSpice", base);
    if (dn <= 0 || dn >= 544) return false;
    if (!CreateDirectoryW(dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    int fn = _snwprintf(out, cap, L"%ls\\%ls", dir, leaf);
    if (fn <= 0 || (size_t)fn >= cap) {
        out[0] = L'\0';
        return false;
    }
    return true;
}

void rs_init_ini_path(rs_win_app_t *app) {
    app->ini_path[0] = L'\0';
    wchar_t exe_w[1024] = { 0 };
    DWORD n = GetModuleFileNameW(nullptr, exe_w, 1024u);
    if (n > 0u && n < 1024u) {
        char exe_u8[2048];
        char ini_u8[2048];
        if (rs_wide_to_utf8(exe_w, exe_u8, sizeof(exe_u8)) &&
            proven_is_ok(rs_profiles_sibling_path(
                proven_u8str_view_from_cstr(exe_u8),
                PROVEN_LIT("rubraspice.ini"),
                ini_u8,
                sizeof(ini_u8)))) {
            rs_utf8_to_wide(ini_u8, app->ini_path, 1024u);
            if (app->ini_path[0] != L'\0') return;
        }
    }
    (void)rs_build_localappdata_path(L"rubraspice.ini", app->ini_path, 1024u);
}

static void rs_config_mark_unread(rs_win_app_t *app, const wchar_t *why) {
    app->cfg_unread = true;
    _snwprintf(app->cfg_problem, 200u, L"%ls", why);
    app->cfg_problem[199] = L'\0';
}

void rs_load_config_from_disk(rs_win_app_t *app) {
    rs_profile_list_init(&app->profiles);
    rs_settings_defaults(&app->settings);
    rs_config_keep_clear(&app->cfg_keep, app->alloc);
    proven_u8str_destroy(app->alloc, &app->cfg_text);
    app->cfg_text = (proven_u8str_t){ 0 };
    app->cfg_exists = false;
    app->cfg_unread = false;
    app->cfg_unread_logged = false;
    app->cfg_problem[0] = L'\0';
    app->last_active_clip_mode = RS_CLIP_BIDIRECTIONAL;
    if (app->ini_path[0] == L'\0') return;

    HANDLE hf = CreateFileW(
        app->ini_path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) {
            wchar_t why[120];
            _snwprintf(why, 120u, L"it could not be opened (Windows error %lu)", (unsigned long)e);
            why[119] = L'\0';
            rs_config_mark_unread(app, why);
        }
        return;
    }
    app->cfg_exists = true;

    LARGE_INTEGER fsz = { 0 };
    if (!GetFileSizeEx(hf, &fsz)) {
        rs_config_mark_unread(app, L"its size could not be read");
    } else if (fsz.QuadPart > 1024 * 1024) {
        rs_config_mark_unread(app, L"it is larger than 1 MiB");
    } else if (fsz.QuadPart > 0) {
        proven_result_mem_mut_t buf = app->alloc.alloc_fn(app->alloc.ctx, (size_t)fsz.QuadPart, 1u);
        if (!proven_is_ok(buf.err)) {
            rs_config_mark_unread(app, L"there was not enough memory to read it");
        } else {
            DWORD got = 0u;
            if (!ReadFile(hf, buf.value.ptr, (DWORD)fsz.QuadPart, &got, nullptr) ||
                got != (DWORD)fsz.QuadPart) {
                rs_config_mark_unread(app, L"it could not be read to the end");
            } else {
                rs_profile_list_t parsed_prof;
                rs_global_settings_t parsed_set;
                proven_err_t pe = rs_config_parse_keep(
                    &parsed_prof, &parsed_set, &app->cfg_keep, app->alloc,
                    (proven_u8str_view_t){ .ptr = buf.value.ptr, .size = got });
                if (proven_is_ok(pe)) {
                    pe = proven_u8str_append_grow(app->alloc, &app->cfg_text,
                                                  (proven_u8str_view_t){ .ptr = buf.value.ptr, .size = got });
                }
                if (pe == PROVEN_ERR_NOMEM) {
                    rs_config_keep_clear(&app->cfg_keep, app->alloc);
                    rs_config_mark_unread(app, L"there was not enough memory to read it");
                } else if (proven_is_ok(pe)) {
                    app->profiles = parsed_prof;
                    app->settings = parsed_set;
                    if (parsed_set.clipboard_mode != RS_CLIP_OFF) {
                        app->last_active_clip_mode = parsed_set.clipboard_mode;
                    }
                    size_t ns = rs_config_keep_sections(&app->cfg_keep);
                    for (size_t i = 0u; i < ns; ++i) {
                        rs_win_log_appendf_utf8("WARN",
                            "[Config] Section [%s] of rubraspice.ini could not be read (saved by a newer "
                            "RubraSpice, or damaged); it is kept as it is", rs_config_keep_section_at(&app->cfg_keep, i)->name);
                    }
                    if (app->cfg_keep.unlisted > 0u) {
                        rs_win_log_appendf_utf8("WARN", "[Config] %zu more sections of rubraspice.ini could not be "
                                                "read; they are kept as they are", app->cfg_keep.unlisted);
                    }
                } else if (pe == PROVEN_ERR_INVALID_FORMAT) {
                    rs_config_mark_unread(app, L"it is not a text file (it holds a NUL byte)");
                } else {
                    rs_config_mark_unread(app, L"it could not be read");
                }
            }
            app->alloc.free_fn(app->alloc.ctx, buf.value.ptr);
        }
    }
    CloseHandle(hf);
}

/* Queues a message box for a failed save, once per distinct failure until a save works. */
static void rs_config_notice(rs_win_app_t *app, DWORD code, const wchar_t *text) {
    if (app->cfg_fail_shown == code) return;
    app->cfg_fail_shown = code;
    _snwprintf(app->cfg_notice, 400u, L"%ls", text);
    app->cfg_notice[399] = L'\0';
    app->cfg_notice_pending = true;
    if (app->conn_win != nullptr) (void)PostMessageW(slit_gui_hwnd(app->conn_win), WM_NULL, 0u, 0);
}

void rs_config_show_notice(rs_win_app_t *app) {
    if (app == nullptr || !app->cfg_notice_pending) return;
    app->cfg_notice_pending = false;
    /* Owned by the window in front (a viewer, maybe full screen or always on top), so it shows
     * above it; else the Connections window. */
    HWND owner = GetActiveWindow();
    if (owner != nullptr && IsWindow(owner)) {
        rs_win_tell(owner, L"RubraSpice", app->cfg_notice, SLIT_GUI_ERROR);
        return;
    }
    /* RubraSpice is in the background: only a message box can be put on top of everything, also of a
     * viewer set Always on Top. */
    owner = app->conn_win != nullptr ? slit_gui_hwnd(app->conn_win) : nullptr;
    if (owner != nullptr && !IsWindow(owner)) owner = nullptr;
    (void)MessageBoxW(owner, app->cfg_notice, L"RubraSpice", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
}

enum { RS_CFG_FAIL_UNREAD = 0xfffffff0u, RS_CFG_FAIL_FORMAT = 0xfffffff1u };

bool rs_save_config_to_disk(rs_win_app_t *app) {
    if (app == nullptr || app->ini_path[0] == L'\0') return false;
    if (app->cfg_unread) {
        /* Never overwrite a file that was not read: it may hold every profile (R3.14). */
        if (!app->cfg_unread_logged) {
            app->cfg_unread_logged = true;
            char why[400];
            (void)rs_wide_to_utf8(app->cfg_problem, why, sizeof(why));
            rs_win_log_appendf_utf8("ERROR", "[Config] Not saving: rubraspice.ini was not read at start (%s)", why);
        }
        wchar_t msg[400];
        _snwprintf(msg, 400u, L"Your change was not saved.\n\nrubraspice.ini could not be read at start (%ls), "
                   L"so RubraSpice does not write it. Fix or move the file, then start RubraSpice again.",
                   app->cfg_problem);
        msg[399] = L'\0';
        rs_config_notice(app, RS_CFG_FAIL_UNREAD, msg);
        return false;
    }
    size_t ini_len = wcsnlen(app->ini_path, 1024u);
    if (ini_len == 0u || ini_len + 4u >= 1024u) return false;
    wchar_t tmp_path[1024];
    _snwprintf(tmp_path, 1024u, L"%ls.tmp", app->ini_path);
    tmp_path[1023] = L'\0';

    /* The file as read, with only what changed written into it (R3.14, plan ini-lines). */
    proven_u8str_t formatted = { 0 };
    proven_err_t fe = app->cfg_exists
        ? rs_config_update(proven_u8str_as_view(&app->cfg_text), &app->profiles, &app->settings,
                           &app->cfg_keep, app->alloc, &formatted)
        : rs_config_format(&app->profiles, &app->settings, app->alloc, &formatted);
    if (!proven_is_ok(fe)) {
        rs_win_log_appendf_utf8("ERROR", "[Config] Failed to prepare rubraspice.ini (error %d)", (int)fe);
        rs_config_notice(app, RS_CFG_FAIL_FORMAT,
                         L"Your change was not saved: RubraSpice could not prepare rubraspice.ini (out of memory?).");
        return false;
    }
    proven_u8str_view_t fv = proven_u8str_as_view(&formatted);
    HANDLE hf = CreateFileW(
        tmp_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    DWORD werr = 0u;
    if (hf != INVALID_HANDLE_VALUE) {
        const uint8_t *p = fv.ptr;
        size_t rem = fv.size;
        ok = true;
        while (rem > 0u) {
            DWORD chunk = (rem > (size_t)0x100000u) ? 0x100000u : (DWORD)rem;
            DWORD wrote = 0u;
            if (!WriteFile(hf, p, chunk, &wrote, nullptr) || wrote == 0u) {
                ok = false;
                werr = GetLastError();
                break;
            }
            p += wrote;
            rem -= (size_t)wrote;
        }
        if (ok && !FlushFileBuffers(hf)) {
            ok = false;
            werr = GetLastError();
        }
        CloseHandle(hf);
    } else {
        werr = GetLastError();
    }
    if (ok && !MoveFileExW(tmp_path, app->ini_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ok = false;
        werr = GetLastError();
    }
    if (!ok) {
        (void)DeleteFileW(tmp_path);
        rs_win_log_appendf_utf8("ERROR", "[Config] Failed to write rubraspice.ini (Win32 error %lu)",
                                (unsigned long)werr);
        wchar_t sys[200] = { 0 };
        DWORD sn = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, werr, 0,
                                  sys, 200u, nullptr);
        while (sn > 0u && (sys[sn - 1u] == L'\r' || sys[sn - 1u] == L'\n' || sys[sn - 1u] == L' ')) sys[--sn] = L'\0';
        wchar_t msg[400];
        _snwprintf(msg, 400u, L"Your change was not saved: rubraspice.ini could not be written.\n\n%ls (Windows error %lu)\n\n"
                   L"Check that the file is not read-only and that its folder can be written.",
                   sn > 0u ? sys : L"", (unsigned long)werr);
        msg[399] = L'\0';
        rs_config_notice(app, werr != 0u ? werr : RS_CFG_FAIL_FORMAT, msg);
        proven_u8str_destroy(app->alloc, &formatted);
        return false;
    }
    /* What is on disk now is what the next save edits; the unreadable list follows it. */
    proven_u8str_destroy(app->alloc, &app->cfg_text);
    app->cfg_text = formatted;
    app->cfg_exists = true;
    app->cfg_fail_shown = 0u;
    proven_result_mem_mut_t tm = app->alloc.alloc_fn(app->alloc.ctx, sizeof(rs_profile_list_t), alignof(rs_profile_list_t));
    if (proven_is_ok(tm.err)) {
        rs_global_settings_t tmp_set;
        rs_config_keep_clear(&app->cfg_keep, app->alloc);
        (void)rs_config_parse_keep((rs_profile_list_t *)tm.value.ptr, &tmp_set, &app->cfg_keep, app->alloc,
                                   proven_u8str_as_view(&app->cfg_text));
        app->alloc.free_fn(app->alloc.ctx, tm.value.ptr);
    }
    return true;
}

bool rs_resolve_downloads_dir(const rs_win_app_t *app, wchar_t *out_dir, size_t cap) {
    if (out_dir == nullptr || cap < 16u) return false;
    out_dir[0] = L'\0';
    if (app != nullptr && app->settings.download_dir[0] != '\0') {
        rs_utf8_to_wide(app->settings.download_dir, out_dir, cap);
    } else {
        wchar_t exe_w[512] = { 0 };
        DWORD en = GetModuleFileNameW(nullptr, exe_w, 512u);
        if (en > 0u && en < 512u) {
            wchar_t *sl = wcsrchr(exe_w, L'\\');
            if (sl == nullptr) sl = wcsrchr(exe_w, L'/');
            if (sl != nullptr) *(sl + 1) = L'\0';
            int sn = _snwprintf(out_dir, cap, L"%lsdownloads", exe_w);
            if (sn <= 0 || (size_t)sn >= cap) out_dir[0] = L'\0';
        }
        if (out_dir[0] == L'\0') {
            (void)rs_build_localappdata_path(L"downloads", out_dir, cap);
        }
    }
    if (out_dir[0] == L'\0') return false;
    if (!CreateDirectoryW(out_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

#endif /* _WIN32 */
