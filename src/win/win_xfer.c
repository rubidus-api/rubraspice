/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session_internal.h"
#include "win_log.h"

#include "proven/error.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

static bool rs_xfer_update_snap_locked(
    rs_win_session_t *s,
    bool active,
    bool is_upload,
    uint32_t id,
    const char *filename,
    uint64_t done,
    uint64_t total,
    const char *status_msg,
    bool force_notify) {
    s->xfer_snap.active = active;
    s->xfer_snap.is_upload = is_upload;
    s->xfer_snap.id = id;
    if (filename != nullptr) {
        strncpy(s->xfer_snap.filename, filename, sizeof(s->xfer_snap.filename) - 1u);
        s->xfer_snap.filename[sizeof(s->xfer_snap.filename) - 1u] = '\0';
    }
    s->xfer_snap.bytes_done = done;
    s->xfer_snap.bytes_total = total;
    if (status_msg != nullptr) {
        strncpy(s->xfer_snap.last_status, status_msg, sizeof(s->xfer_snap.last_status) - 1u);
        s->xfer_snap.last_status[sizeof(s->xfer_snap.last_status) - 1u] = '\0';
    }
    uint64_t now = GetTickCount64();
    uint64_t *last_ms = is_upload ? &s->up.last_ui_notify_ms : &s->dn.last_ui_notify_ms;
    if (force_notify || now - *last_ms >= 150u) {
        *last_ms = now;
        return true;
    }
    return false;
}

void rs_take_download_close_locked(
    rs_win_session_t *s,
    bool delete_partial,
    const char *status_msg,
    HANDLE *out_hf,
    wchar_t out_del_path[1024],
    bool *out_notify) {
    if (out_hf != nullptr) *out_hf = INVALID_HANDLE_VALUE;
    if (out_del_path != nullptr) out_del_path[0] = L'\0';
    if (out_notify != nullptr) *out_notify = false;
    if (s->dn.hf != nullptr && s->dn.hf != INVALID_HANDLE_VALUE) {
        if (out_hf != nullptr) *out_hf = s->dn.hf;
        else CloseHandle(s->dn.hf);
        s->dn.hf = INVALID_HANDLE_VALUE;
    }
    if (delete_partial && s->dn.full_path[0] != L'\0') {
        if (out_del_path != nullptr) {
            wcsncpy(out_del_path, s->dn.full_path, 1023u);
            out_del_path[1023] = L'\0';
        }
    }
    bool was_active = s->dn.active;
    uint32_t id = s->dn.id;
    uint64_t done = s->dn.bytes_done;
    uint64_t total = s->dn.bytes_total;
    char fname[RS_PROFILE_CA_CAP];
    memcpy(fname, s->dn.filename, sizeof(fname));
    s->dn.active = false;
    s->dn.full_path[0] = L'\0';
    if (was_active) {
        bool n = rs_xfer_update_snap_locked(s, false, false, id, fname, done, total, status_msg, true);
        if (out_notify != nullptr) *out_notify = n;
    }
}

void rs_take_upload_close_locked(
    rs_win_session_t *s,
    const char *status_msg,
    HANDLE *out_hf,
    bool *out_notify) {
    if (out_hf != nullptr) *out_hf = INVALID_HANDLE_VALUE;
    if (out_notify != nullptr) *out_notify = false;
    if (s->up.hf != nullptr && s->up.hf != INVALID_HANDLE_VALUE) {
        if (out_hf != nullptr) *out_hf = s->up.hf;
        else CloseHandle(s->up.hf);
        s->up.hf = INVALID_HANDLE_VALUE;
    }
    bool was_active = s->up.active;
    uint32_t id = s->up.id;
    uint64_t done = s->up.bytes_done;
    uint64_t total = s->up.bytes_total;
    char fname[RS_PROFILE_CA_CAP];
    memcpy(fname, s->up.filename, sizeof(fname));
    s->up.active = false;
    s->up.waiting_start_ack = false;
    if (was_active) {
        bool n = rs_xfer_update_snap_locked(s, false, true, id, fname, done, total, status_msg, true);
        if (out_notify != nullptr) *out_notify = n;
    }
}

void rs_close_download_locked(rs_win_session_t *s, bool delete_partial, const char *status_msg) {
    HANDLE hf = INVALID_HANDLE_VALUE;
    wchar_t del_path[1024] = { 0 };
    rs_take_download_close_locked(s, delete_partial, status_msg, &hf, del_path, nullptr);
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    if (del_path[0] != L'\0') DeleteFileW(del_path);
}

void rs_close_upload_locked(rs_win_session_t *s, const char *status_msg) {
    HANDLE hf = INVALID_HANDLE_VALUE;
    rs_take_upload_close_locked(s, status_msg, &hf, nullptr);
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
}

static void rs_write_motw_zone_identifier(const wchar_t *file_path) {
    if (file_path == nullptr || file_path[0] == L'\0') return;
    wchar_t ads_path[1056] = { 0 };
    int n = _snwprintf(ads_path, 1056u, L"%ls:Zone.Identifier", file_path);
    if (n <= 0 || n >= 1056) return;
    HANDLE hads = CreateFileW(
        ads_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hads != INVALID_HANDLE_VALUE) {
        static const char k_motw[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
        DWORD wrote = 0u;
        (void)WriteFile(hads, k_motw, (DWORD)(sizeof(k_motw) - 1u), &wrote, nullptr);
        CloseHandle(hads);
    }
}

static bool rs_resolve_localappdata_downloads_w(wchar_t *dir_w, size_t dir_cap) {
    wchar_t app_dir[512] = { 0 };
    DWORD lalen = GetEnvironmentVariableW(L"LOCALAPPDATA", app_dir, 512u);
    if (lalen == 0u || lalen >= 512u) return false;
    wchar_t base_dir[544] = { 0 };
    int bn = _snwprintf(base_dir, 544u, L"%ls\\RubraSpice", app_dir);
    if (bn <= 0 || bn >= 544) return false;
    if (!CreateDirectoryW(base_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    int sn = _snwprintf(dir_w, dir_cap, L"%ls\\downloads", base_dir);
    if (sn <= 0 || (size_t)sn >= dir_cap) return false;
    if (!CreateDirectoryW(dir_w, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

static bool rs_resolve_download_dir_w(
    const rs_global_settings_t *settings,
    wchar_t *dir_w,
    size_t dir_cap) {
    if (dir_w == nullptr || dir_cap < 16u) return false;
    dir_w[0] = L'\0';
    if (settings != nullptr && settings->download_dir[0] != '\0') {
        int wn = MultiByteToWideChar(CP_UTF8, 0, settings->download_dir, -1, dir_w, (int)dir_cap);
        if (wn <= 0) return false;
        dir_w[dir_cap - 1u] = L'\0';
        return CreateDirectoryW(dir_w, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
    }
    wchar_t exe_w[512] = { 0 };
    DWORD en = GetModuleFileNameW(nullptr, exe_w, 512u);
    if (en > 0u && en < 512u) {
        wchar_t *sl = wcsrchr(exe_w, L'\\');
        if (sl == nullptr) sl = wcsrchr(exe_w, L'/');
        if (sl != nullptr) *(sl + 1) = L'\0';
        int sn = _snwprintf(dir_w, dir_cap, L"%lsdownloads", exe_w);
        if (sn > 0 && (size_t)sn < dir_cap &&
            (CreateDirectoryW(dir_w, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)) {
            return true;
        }
    }
    return rs_resolve_localappdata_downloads_w(dir_w, dir_cap);
}

static HANDLE rs_create_in_dir_atomic(
    const wchar_t *dir_w,
    const wchar_t *wname,
    wchar_t *out_path,
    size_t out_cap) {
    size_t dlen = wcslen(dir_w);
    const wchar_t *sep = (dlen > 0u && (dir_w[dlen - 1u] == L'\\' || dir_w[dlen - 1u] == L'/')) ? L"" : L"\\";
    int n0 = _snwprintf(out_path, out_cap, L"%ls%ls%ls", dir_w, sep, wname);
    if (n0 <= 0 || (size_t)n0 >= out_cap) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE hf = CreateFileW(
        out_path, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        rs_write_motw_zone_identifier(out_path);
        return hf;
    }
    if (GetLastError() != ERROR_FILE_EXISTS) {
        return INVALID_HANDLE_VALUE;
    }

    const wchar_t *dot = wcsrchr(wname, L'.');
    wchar_t stem[260] = { 0 };
    const wchar_t *ext = L"";
    if (dot != nullptr && dot != wname) {
        size_t slen = (size_t)(dot - wname);
        wcsncpy(stem, wname, slen < 259u ? slen : 259u);
        stem[slen < 259u ? slen : 259u] = L'\0';
        ext = dot;
    } else {
        wcsncpy(stem, wname, 259u);
    }

    for (unsigned idx = 1u; idx < 1000u; ++idx) {
        int ni = _snwprintf(out_path, out_cap, L"%ls%ls%ls (%u)%ls", dir_w, sep, stem, idx, ext);
        if (ni <= 0 || (size_t)ni >= out_cap) {
            return INVALID_HANDLE_VALUE;
        }
        hf = CreateFileW(
            out_path, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            rs_write_motw_zone_identifier(out_path);
            return hf;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) {
            return INVALID_HANDLE_VALUE;
        }
    }
    return INVALID_HANDLE_VALUE;
}

static HANDLE rs_create_download_file_atomic(
    const rs_global_settings_t *settings,
    const char *safe_name_utf8,
    wchar_t *out_path,
    size_t out_cap) {
    if (safe_name_utf8 == nullptr || safe_name_utf8[0] == '\0' || out_path == nullptr || out_cap < 16u) {
        return INVALID_HANDLE_VALUE;
    }
    wchar_t wname[260] = { 0 };
    if (MultiByteToWideChar(CP_UTF8, 0, safe_name_utf8, -1, wname, 260) <= 0) {
        return INVALID_HANDLE_VALUE;
    }
    wchar_t dir_w[512] = { 0 };
    if (rs_resolve_download_dir_w(settings, dir_w, 512u)) {
        HANDLE hf = rs_create_in_dir_atomic(dir_w, wname, out_path, out_cap);
        if (hf != INVALID_HANDLE_VALUE) return hf;
    }
    if (settings == nullptr || settings->download_dir[0] == '\0') {
        DWORD le = GetLastError();
        if (le == ERROR_ACCESS_DENIED || le == ERROR_WRITE_PROTECT || le == ERROR_PATH_NOT_FOUND) {
            wchar_t fb_dir[512] = { 0 };
            if (rs_resolve_localappdata_downloads_w(fb_dir, 512u)) {
                return rs_create_in_dir_atomic(fb_dir, wname, out_path, out_cap);
            }
        }
    }
    return INVALID_HANDLE_VALUE;
}

static void rs_xfer_activate_download_file(
    rs_win_session_t *s,
    const rs_global_settings_t *cfg_copy,
    uint32_t xid,
    const char *fname,
    uint64_t fsize,
    uint32_t *out_status) {
    wchar_t dl_path[1024] = { 0 };
    HANDLE hf = rs_create_download_file_atomic(cfg_copy, fname, dl_path, 1024u);
    uint32_t st = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
    bool notify = false;
    if (hf != INVALID_HANDLE_VALUE && fsize == 0u) {
        CloseHandle(hf);
        hf = INVALID_HANDLE_VALUE;
        EnterCriticalSection(&s->agent_lock);
        if (s->agent_connected && !s->dn.active) {
            st = RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS;
            notify = rs_xfer_update_snap_locked(
                s, false, false, xid, fname, 0u, 0u, "Downloaded (0 B)", true);
        }
        rs_agent_queue_xfer_status_locked(s, xid, st);
        LeaveCriticalSection(&s->agent_lock);
        if (st != RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS && dl_path[0] != L'\0') {
            DeleteFileW(dl_path);
        }
    } else {
        HANDLE close_extra = INVALID_HANDLE_VALUE;
        EnterCriticalSection(&s->agent_lock);
        if (hf != INVALID_HANDLE_VALUE && s->agent_connected && !s->dn.active) {
            s->dn.active = true;
            s->dn.id = xid;
            s->dn.hf = hf;
            s->dn.bytes_done = 0u;
            s->dn.bytes_total = fsize;
            strncpy(s->dn.filename, fname, sizeof(s->dn.filename) - 1u);
            s->dn.filename[sizeof(s->dn.filename) - 1u] = '\0';
            wcsncpy(s->dn.full_path, dl_path, 1023u);
            s->dn.full_path[1023] = L'\0';
            st = RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA;
            notify = rs_xfer_update_snap_locked(
                s, true, false, xid, fname, 0u, fsize, "Downloading...", true);
        } else {
            close_extra = hf;
        }
        rs_agent_queue_xfer_status_locked(s, xid, st);
        LeaveCriticalSection(&s->agent_lock);
        if (close_extra != INVALID_HANDLE_VALUE) {
            CloseHandle(close_extra);
            DeleteFileW(dl_path);
        }
    }
    if (notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
    if (out_status != nullptr) *out_status = st;
}

void rs_xfer_handle_agent_msg(
    rs_win_session_t *s,
    uint32_t type,
    proven_mem_view_t payload) {
    switch (type) {
    case RS_VD_AGENT_FILE_XFER_START: {
        uint32_t xid = 0u;
        char fname[RS_PROFILE_CA_CAP] = { 0 };
        uint64_t fsize = 0u;
        uint32_t reply_status = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
        bool parsed = proven_is_ok(rs_vdagent_parse_file_xfer_start(
            payload, &xid, fname, sizeof(fname), &fsize));
        if (!parsed && payload.size >= 4u) {
            xid = rs_get_u32_le(payload.ptr);
        }

        rs_global_settings_t cfg_copy = { 0 };
        bool try_auto_open = false;
        bool ask_user = false;
        bool have_xid_for_reply = (parsed || payload.size >= 4u);

        EnterCriticalSection(&s->agent_lock);
        if (!s->settings.file_xfer_enabled || s->settings.download_policy == RS_DL_POLICY_OFF) {
            reply_status = RS_VD_AGENT_FILE_XFER_STATUS_DISABLED;
        } else if (!parsed || fsize > RS_WIN_DL_MAX_BYTES || s->dn.active || s->dn_prompt_pending) {
            reply_status = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
        } else if (s->settings.download_policy == RS_DL_POLICY_ASK) {
            s->dn_prompt_pending = true;
            s->dn_prompt_decided = false;
            s->dn_prompt_accept = false;
            s->dn_prompt_id = xid;
            s->dn_prompt_size = fsize;
            snprintf(s->dn_prompt_name, sizeof(s->dn_prompt_name), "%s", fname);
            s->dn_prompt_name[sizeof(s->dn_prompt_name) - 1u] = '\0';
            ask_user = true;
        } else {
            cfg_copy = s->settings;
            try_auto_open = true;
        }
        if (!ask_user && !try_auto_open && have_xid_for_reply) {
            rs_agent_queue_xfer_status_locked(s, xid, reply_status);
        }
        LeaveCriticalSection(&s->agent_lock);

        if (ask_user) {
            rs_sess_post_ui(s, WM_APP_XFER_ASK, (WPARAM)xid, 0);
            rs_win_log_appendf_utf8("INFO", "[Xfer] Awaiting user confirmation for id=%u \"%s\" (%llu B)",
                                    (unsigned)xid, fname, (unsigned long long)fsize);
            break;
        }
        if (try_auto_open) {
            rs_xfer_activate_download_file(s, &cfg_copy, xid, fname, fsize, &reply_status);
        }
        if (parsed) {
            rs_win_log_appendf_utf8("INFO", "[Xfer] Download id=%u \"%s\" (%llu B) -> %s",
                                    (unsigned)xid, fname, (unsigned long long)fsize,
                                    rs_vdagent_xfer_status_name(reply_status));
        }
        break;
    }

    case RS_VD_AGENT_FILE_XFER_DATA: {
        uint32_t xid = 0u;
        proven_mem_view_t dview = { 0 };
        if (!proven_is_ok(rs_vdagent_parse_file_xfer_data(payload, &xid, &dview))) break;
        bool finished = false;
        bool failed = false;
        char fname[RS_PROFILE_CA_CAP] = { 0 };
        uint64_t total = 0u;

        HANDLE hf = INVALID_HANDLE_VALUE;
        uint64_t rem = 0u;
        EnterCriticalSection(&s->agent_lock);
        if (s->dn.active && s->dn.id == xid && s->dn.hf != INVALID_HANDLE_VALUE) {
            hf = s->dn.hf;
            rem = s->dn.bytes_total - s->dn.bytes_done;
        }
        LeaveCriticalSection(&s->agent_lock);

        if (hf == INVALID_HANDLE_VALUE) break;

        if (dview.size > rem) {
            HANDLE close_hf = INVALID_HANDLE_VALUE;
            wchar_t del_path[1024] = { 0 };
            bool notify = false;
            EnterCriticalSection(&s->agent_lock);
            if (s->dn.active && s->dn.id == xid) {
                failed = true;
                snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                total = s->dn.bytes_total;
                rs_take_download_close_locked(s, true, "Download error: size mismatch", &close_hf, del_path, &notify);
                rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
            }
            LeaveCriticalSection(&s->agent_lock);
            if (notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
            if (close_hf != INVALID_HANDLE_VALUE) CloseHandle(close_hf);
            if (del_path[0] != L'\0') DeleteFileW(del_path);
        } else {
            DWORD wrote = 0u;
            BOOL wok = (dview.size == 0u) ||
                       (WriteFile(hf, dview.ptr, (DWORD)dview.size, &wrote, nullptr) &&
                        wrote == (DWORD)dview.size);
            HANDLE close_hf = INVALID_HANDLE_VALUE;
            wchar_t del_path[1024] = { 0 };
            bool notify = false;
            EnterCriticalSection(&s->agent_lock);
            if (s->dn.active && s->dn.id == xid) {
                if (!wok) {
                    failed = true;
                    snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                    total = s->dn.bytes_total;
                    rs_take_download_close_locked(s, true, "Download error: disk write failed", &close_hf, del_path, &notify);
                    rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                } else {
                    s->dn.bytes_done += dview.size;
                    if (s->dn.bytes_done >= s->dn.bytes_total) {
                        finished = true;
                        snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                        total = s->dn.bytes_total;
                        rs_take_download_close_locked(s, false, "Download complete", &close_hf, del_path, &notify);
                        rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS);
                    } else {
                        notify = rs_xfer_update_snap_locked(
                            s, true, false, xid, s->dn.filename,
                            s->dn.bytes_done, s->dn.bytes_total, "Downloading...", false);
                    }
                }
            }
            LeaveCriticalSection(&s->agent_lock);
            if (notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
            if (close_hf != INVALID_HANDLE_VALUE) CloseHandle(close_hf);
            if (del_path[0] != L'\0') DeleteFileW(del_path);
        }

        if (finished) {
            rs_win_log_appendf_utf8("INFO", "[Xfer] Download complete: \"%s\" (%llu B)",
                                    fname, (unsigned long long)total);
        } else if (failed) {
            rs_win_log_appendf_utf8("ERROR", "[Xfer] Download failed: \"%s\" (%llu B)",
                                    fname, (unsigned long long)total);
        }
        break;
    }

    case RS_VD_AGENT_FILE_XFER_STATUS: {
        uint32_t xid = 0u, st = 0u;
        if (!proven_is_ok(rs_vdagent_parse_file_xfer_status(payload, &xid, &st))) break;
        char log_line[320] = { 0 };
        const char *lvl = "INFO";
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        bool notify = false;

        EnterCriticalSection(&s->agent_lock);
        if (s->up.active && s->up.id == xid) {
            if (st == RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
                s->up.waiting_start_ack = false;
                notify = rs_xfer_update_snap_locked(
                    s, true, true, xid, s->up.filename,
                    s->up.bytes_done, s->up.bytes_total, "Uploading...", true);
            } else {
                char msg[160];
                if (st == RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS) {
                    snprintf(msg, sizeof(msg), "Uploaded \"%s\"", s->up.filename);
                } else {
                    lvl = "WARN";
                    snprintf(msg, sizeof(msg), "Upload %s", rs_vdagent_xfer_status_name(st));
                }
                msg[sizeof(msg) - 1u] = '\0';
                snprintf(log_line, sizeof(log_line), "[Xfer] Upload id=%u \"%s\": %s",
                         (unsigned)xid, s->up.filename, rs_vdagent_xfer_status_name(st));
                rs_take_upload_close_locked(s, msg, &up_hf, &notify);
            }
        } else if (s->dn.active && s->dn.id == xid && st != RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
            bool del_partial = (st != RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS ||
                                s->dn.bytes_done != s->dn.bytes_total);
            lvl = del_partial ? "WARN" : "INFO";
            snprintf(log_line, sizeof(log_line), "[Xfer] Download id=%u \"%s\": %s",
                     (unsigned)xid, s->dn.filename, rs_vdagent_xfer_status_name(st));
            rs_take_download_close_locked(
                s, del_partial, rs_vdagent_xfer_status_name(st), &dn_hf, dn_del, &notify);
        } else if (s->dn_prompt_pending && s->dn_prompt_id == xid &&
                   st != RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
            lvl = "WARN";
            snprintf(log_line, sizeof(log_line), "[Xfer] Pending download id=%u \"%s\": %s",
                     (unsigned)xid, s->dn_prompt_name, rs_vdagent_xfer_status_name(st));
            s->dn_prompt_pending = false;
            s->dn_prompt_decided = false;
            s->dn_prompt_accept = false;
        }
        LeaveCriticalSection(&s->agent_lock);

        if (notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        if (log_line[0] != '\0') {
            rs_win_log_append_utf8(lvl, log_line);
        }
        break;
    }

    default:
        break;
    }
}

void rs_xfer_service_tx(rs_win_session_t *s) {
    HANDLE cancel_up_hf = INVALID_HANDLE_VALUE;
    HANDLE cancel_dn_hf = INVALID_HANDLE_VALUE;
    wchar_t cancel_dn_del[1024] = { 0 };
    bool have_prompt_decision = false;
    bool prompt_accept = false;
    uint32_t prompt_id = 0u;
    uint64_t prompt_size = 0u;
    char prompt_name[RS_PROFILE_CA_CAP] = { 0 };
    rs_global_settings_t prompt_cfg = { 0 };

    bool try_open_upload = false;
    wchar_t up_wpath[1024] = { 0 };
    HANDLE pump_up_hf = INVALID_HANDLE_VALUE;
    DWORD pump_to_read = 0u;
    bool tx_notify = false;

    EnterCriticalSection(&s->agent_lock);
    if (s->cancel_xfers_req) {
        bool n_up = false, n_dn = false;
        s->cancel_xfers_req = false;
        s->upload_count = 0u;
        s->upload_head = 0u;
        if (s->up.active) {
            rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
            rs_take_upload_close_locked(s, "Cancelled", &cancel_up_hf, &n_up);
        }
        if (s->dn.active) {
            rs_agent_queue_xfer_status_locked(s, s->dn.id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
            rs_take_download_close_locked(s, true, "Cancelled", &cancel_dn_hf, cancel_dn_del, &n_dn);
        }
        if (s->dn_prompt_pending) {
            s->dn_prompt_pending = false;
            s->dn_prompt_decided = false;
            rs_agent_queue_xfer_status_locked(s, s->dn_prompt_id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
        }
        tx_notify = n_up || n_dn;
    }

    if (s->agent_connected) {
        if (s->dn_prompt_pending && s->dn_prompt_decided) {
            have_prompt_decision = true;
            prompt_accept = s->dn_prompt_accept;
            prompt_id = s->dn_prompt_id;
            prompt_size = s->dn_prompt_size;
            memcpy(prompt_name, s->dn_prompt_name, sizeof(prompt_name));
            prompt_cfg = s->settings;
            s->dn_prompt_pending = false;
            s->dn_prompt_decided = false;
            if (!prompt_accept) {
                rs_agent_queue_xfer_status_locked(s, prompt_id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
            }
        }
        if (!s->up.active && s->upload_count > 0u) {
            wcsncpy(up_wpath, s->upload_q[s->upload_head], 1023u);
            up_wpath[1023] = L'\0';
            s->upload_head = (s->upload_head + 1u) % RS_WIN_UPLOAD_Q_CAP;
            --s->upload_count;
            try_open_upload = true;
        } else if (s->up.active && !s->up.waiting_start_ack &&
                   s->up.hf != INVALID_HANDLE_VALUE && s->tx_count < 32u) {
            uint64_t rem = (s->up.bytes_total > s->up.bytes_done)
                ? (s->up.bytes_total - s->up.bytes_done)
                : 0u;
            if (rem > 0u) {
                pump_up_hf = s->up.hf;
                pump_to_read = (rem < (uint64_t)RS_WIN_XFER_CHUNK)
                    ? (DWORD)rem
                    : (DWORD)RS_WIN_XFER_CHUNK;
            } else {
                if (s->up.bytes_total == 0u) {
                    proven_mem_t dmsg = { 0 };
                    if (proven_is_ok(rs_vdagent_encode_file_xfer_data(
                            s->up.id, (proven_mem_view_t){ 0 }, s->alloc, &dmsg))) {
                        (void)rs_agent_queue_msg_locked(
                            s, RS_VD_AGENT_FILE_XFER_DATA, 0u, proven_mem_view_from_owned(dmsg));
                        s->alloc.free_fn(s->alloc.ctx, dmsg.ptr);
                    }
                }
                pump_up_hf = s->up.hf;
                s->up.hf = INVALID_HANDLE_VALUE;
                if (rs_xfer_update_snap_locked(
                        s, true, true, s->up.id, s->up.filename,
                        s->up.bytes_done, s->up.bytes_total,
                        "Waiting for guest confirmation...", true)) {
                    tx_notify = true;
                }
            }
        }
    }
    LeaveCriticalSection(&s->agent_lock);

    if (tx_notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
    if (cancel_up_hf != INVALID_HANDLE_VALUE) CloseHandle(cancel_up_hf);
    if (cancel_dn_hf != INVALID_HANDLE_VALUE) CloseHandle(cancel_dn_hf);
    if (cancel_dn_del[0] != L'\0') DeleteFileW(cancel_dn_del);
    if (pump_up_hf != INVALID_HANDLE_VALUE && pump_to_read == 0u) {
        CloseHandle(pump_up_hf);
        pump_up_hf = INVALID_HANDLE_VALUE;
    }

    if (have_prompt_decision) {
        if (!prompt_accept) {
            rs_win_log_appendf_utf8("INFO", "[Xfer] User declined download id=%u \"%s\"",
                                    (unsigned)prompt_id, prompt_name);
        } else {
            uint32_t st = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
            rs_xfer_activate_download_file(s, &prompt_cfg, prompt_id, prompt_name, prompt_size, &st);
            rs_win_log_appendf_utf8("INFO", "[Xfer] Download id=%u \"%s\" (%llu B) -> %s",
                                    (unsigned)prompt_id, prompt_name, (unsigned long long)prompt_size,
                                    rs_vdagent_xfer_status_name(st));
        }
    }

    char started_up_name[RS_PROFILE_CA_CAP] = { 0 };
    uint64_t started_up_size = 0u;
    uint32_t started_up_id = 0u;
    bool did_start_up = false;
    bool start_notify = false;
    if (try_open_upload) {
        HANDLE hf = CreateFileW(up_wpath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hf == INVALID_HANDLE_VALUE) {
            rs_win_log_appendf_utf8("WARN", "[Xfer] Failed to open file for upload (err=%lu)",
                                    (unsigned long)GetLastError());
        } else {
            LARGE_INTEGER fsz = { 0 };
            const wchar_t *base = wcsrchr(up_wpath, L'\\');
            if (base == nullptr) base = wcsrchr(up_wpath, L'/');
            base = (base != nullptr) ? (base + 1) : up_wpath;
            char utf8_name[768] = { 0 };
            char safe_name[RS_PROFILE_CA_CAP] = { 0 };
            int un = WideCharToMultiByte(CP_UTF8, 0, base, -1, utf8_name, sizeof(utf8_name), nullptr, nullptr);
            if (GetFileSizeEx(hf, &fsz) && fsz.QuadPart >= 0 && un > 0 &&
                proven_is_ok(rs_vdagent_sanitize_filename(
                    proven_u8str_view_from_cstr(utf8_name), safe_name, sizeof(safe_name)))) {
                uint8_t sbuf[1024];
                size_t slen = 0u;
                uint32_t xid = 0u;
                bool keep_open = false;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && !s->up.active) {
                    if (s->next_xfer_id < 0x10000u) s->next_xfer_id = 0x10000u;
                    xid = ++s->next_xfer_id;
                    while (xid == 0u ||
                           (s->dn.active && xid == s->dn.id) ||
                           (s->dn_prompt_pending && xid == s->dn_prompt_id)) {
                        xid = ++s->next_xfer_id;
                    }
                    if (proven_is_ok(rs_vdagent_encode_file_xfer_start(
                            xid, safe_name, (uint64_t)fsz.QuadPart, sbuf, sizeof(sbuf), &slen)) &&
                        proven_is_ok(rs_agent_queue_msg_locked(
                            s, RS_VD_AGENT_FILE_XFER_START, 0u,
                            (proven_mem_view_t){ .ptr = sbuf, .size = slen }))) {
                        s->up.active = true;
                        s->up.id = xid;
                        s->up.hf = hf;
                        s->up.waiting_start_ack = true;
                        s->up.bytes_done = 0u;
                        s->up.bytes_total = (uint64_t)fsz.QuadPart;
                        strncpy(s->up.filename, safe_name, sizeof(s->up.filename) - 1u);
                        s->up.filename[sizeof(s->up.filename) - 1u] = '\0';
                        start_notify = rs_xfer_update_snap_locked(
                            s, true, true, xid, safe_name, 0u, s->up.bytes_total,
                            "Starting upload...", true);
                        did_start_up = true;
                        started_up_id = xid;
                        started_up_size = s->up.bytes_total;
                        snprintf(started_up_name, sizeof(started_up_name), "%s", safe_name);
                        keep_open = true;
                    }
                }
                LeaveCriticalSection(&s->agent_lock);
                if (start_notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
                if (!keep_open) CloseHandle(hf);
            } else {
                CloseHandle(hf);
                rs_win_log_append_utf8("WARN", "[Xfer] Skipped upload: unsupported or empty filename");
            }
        }
    }

    if (pump_up_hf != INVALID_HANDLE_VALUE && pump_to_read > 0u) {
        uint8_t rbuf[RS_WIN_XFER_CHUNK];
        DWORD got = 0u;
        BOOL rok = ReadFile(pump_up_hf, rbuf, pump_to_read, &got, nullptr);
        HANDLE close_hf = INVALID_HANDLE_VALUE;
        bool up_read_failed = false;
        bool pump_notify = false;
        proven_mem_t dmsg = { 0 };
        if (rok && got > 0u) {
            EnterCriticalSection(&s->agent_lock);
            uint32_t up_id = (s->up.active && s->up.hf == pump_up_hf) ? s->up.id : 0u;
            LeaveCriticalSection(&s->agent_lock);
            if (up_id != 0u) {
                (void)rs_vdagent_encode_file_xfer_data(
                    up_id, (proven_mem_view_t){ .ptr = rbuf, .size = got },
                    s->alloc, &dmsg);
            }
        }

        EnterCriticalSection(&s->agent_lock);
        if (s->up.active && s->up.hf == pump_up_hf) {
            if (rok && got > 0u) {
                proven_err_t qerr = (dmsg.ptr != nullptr)
                    ? rs_agent_queue_msg_locked(
                        s, RS_VD_AGENT_FILE_XFER_DATA, 0u, proven_mem_view_from_owned(dmsg))
                    : PROVEN_ERR_NOMEM;
                if (!proven_is_ok(qerr)) {
                    up_read_failed = true;
                    rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                    rs_take_upload_close_locked(s, "Upload error: queue failed", &close_hf, &pump_notify);
                } else {
                    s->up.bytes_done += got;
                    bool done = (s->up.bytes_done >= s->up.bytes_total);
                    pump_notify = rs_xfer_update_snap_locked(
                        s, true, true, s->up.id, s->up.filename,
                        s->up.bytes_done, s->up.bytes_total,
                        done ? "Waiting for guest confirmation..." : "Uploading...", done);
                    if (done) {
                        close_hf = s->up.hf;
                        s->up.hf = INVALID_HANDLE_VALUE;
                    }
                }
            } else {
                if (s->up.bytes_done >= s->up.bytes_total) {
                    close_hf = s->up.hf;
                    s->up.hf = INVALID_HANDLE_VALUE;
                    pump_notify = rs_xfer_update_snap_locked(
                        s, true, true, s->up.id, s->up.filename,
                        s->up.bytes_done, s->up.bytes_total,
                        "Waiting for guest confirmation...", true);
                } else {
                    up_read_failed = true;
                    rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                    rs_take_upload_close_locked(s, "Upload error: read failed", &close_hf, &pump_notify);
                }
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        if (dmsg.ptr != nullptr) s->alloc.free_fn(s->alloc.ctx, dmsg.ptr);
        if (pump_notify) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
        if (close_hf != INVALID_HANDLE_VALUE) CloseHandle(close_hf);
        if (up_read_failed) {
            rs_win_log_append_utf8("ERROR", "[Xfer] Upload aborted due to read/queue error");
        }
    }

    if (did_start_up) {
        rs_win_log_appendf_utf8("INFO", "[Xfer] Upload start id=%u \"%s\" (%llu B)",
                                (unsigned)started_up_id, started_up_name, (unsigned long long)started_up_size);
    }
}

bool rs_win_session_upload_file(rs_win_session_t *s, const wchar_t *file_path) {
    if (s == nullptr || file_path == nullptr || file_path[0] == L'\0') return false;
    bool queued = false;
    bool agent_ok = false;
    bool enabled = false;
    EnterCriticalSection(&s->agent_lock);
    enabled = s->settings.file_xfer_enabled;
    agent_ok = s->agent_connected;
    if (enabled && agent_ok && s->upload_count < RS_WIN_UPLOAD_Q_CAP) {
        size_t tail = (s->upload_head + s->upload_count) % RS_WIN_UPLOAD_Q_CAP;
        wcsncpy(s->upload_q[tail], file_path, 1023u);
        s->upload_q[tail][1023] = L'\0';
        ++s->upload_count;
        queued = true;
    }
    LeaveCriticalSection(&s->agent_lock);
    if (!enabled) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload skipped: file transfer is disabled in Settings");
    } else if (!agent_ok) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload skipped: guest vdagent is not connected");
    } else if (!queued) {
        rs_win_log_append_utf8("WARN", "[Xfer] Upload queue is full");
    }
    return queued;
}

void rs_win_session_cancel_xfers(rs_win_session_t *s) {
    if (s == nullptr) return;
    EnterCriticalSection(&s->agent_lock);
    s->cancel_xfers_req = true;
    LeaveCriticalSection(&s->agent_lock);
}

bool rs_win_session_get_xfer_status(rs_win_session_t *s, rs_win_xfer_info_t *out) {
    if (s == nullptr || out == nullptr) return false;
    EnterCriticalSection(&s->agent_lock);
    *out = s->xfer_snap;
    LeaveCriticalSection(&s->agent_lock);
    return out->active;
}

bool rs_win_session_peek_download_prompt(rs_win_session_t *s, rs_win_dl_prompt_t *out) {
    if (s == nullptr || out == nullptr) return false;
    bool ok = false;
    EnterCriticalSection(&s->agent_lock);
    if (s->dn_prompt_pending && !s->dn_prompt_decided) {
        out->id = s->dn_prompt_id;
        out->bytes_total = s->dn_prompt_size;
        snprintf(out->filename, sizeof(out->filename), "%s", s->dn_prompt_name);
        out->filename[sizeof(out->filename) - 1u] = '\0';
        ok = true;
    }
    LeaveCriticalSection(&s->agent_lock);
    return ok;
}

void rs_win_session_respond_download_prompt(rs_win_session_t *s, uint32_t id, bool accept) {
    if (s == nullptr) return;
    EnterCriticalSection(&s->agent_lock);
    if (s->dn_prompt_pending && s->dn_prompt_id == id && !s->dn_prompt_decided) {
        s->dn_prompt_accept = accept;
        s->dn_prompt_decided = true;
    }
    LeaveCriticalSection(&s->agent_lock);
}

#endif /* _WIN32 */
