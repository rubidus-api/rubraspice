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
    (void)MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)cap);
    out[cap - 1u] = L'\0';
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
                    if (app->cfg_keep.count > ns) {
                        rs_win_log_append_utf8("INFO", "[Config] Lines with settings this version does not know are kept");
                    }
                } else if (pe == PROVEN_ERR_INVALID_FORMAT) {
                    rs_config_mark_unread(app, L"it is not a text file (it holds a NUL byte)");
                } else if (pe == PROVEN_ERR_OUT_OF_BOUNDS) {
                    rs_config_mark_unread(app, L"it has too many sections this version cannot read");
                } else {
                    rs_config_mark_unread(app, L"it could not be read");
                }
            }
            app->alloc.free_fn(app->alloc.ctx, buf.value.ptr);
        }
    }
    CloseHandle(hf);
}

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
        return false;
    }
    size_t ini_len = wcsnlen(app->ini_path, 1024u);
    if (ini_len == 0u || ini_len + 4u >= 1024u) return false;
    wchar_t tmp_path[1024];
    _snwprintf(tmp_path, 1024u, L"%ls.tmp", app->ini_path);
    tmp_path[1023] = L'\0';

    proven_u8str_t formatted = { 0 };
    if (!proven_is_ok(rs_config_format_keep(&app->profiles, &app->settings, &app->cfg_keep, app->alloc, &formatted))) {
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
    }
    proven_u8str_destroy(app->alloc, &formatted);
    return ok;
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
