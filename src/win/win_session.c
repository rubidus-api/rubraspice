/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_session.h"
#include "win_codec.h"
#include "win_log.h"

#include "proven/error.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_vdagent.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

enum {
    RS_WIN_INP_Q_CAP    = 256u,
    RS_WIN_CA_MAX_BYTES = (1024u * 1024u),
    RS_WIN_AGENT_TX_CAP = 2048u,
    RS_WIN_UPLOAD_Q_CAP = 16u,
    RS_WIN_XFER_CHUNK   = 16384u,
    RS_WIN_CLIP_MAX_BYTES = (2u * 1024u * 1024u),
    RS_WIN_DL_MAX_BYTES = (2u * 1024u * 1024u * 1024ULL),
};

typedef struct {
    uint8_t *bytes;
    size_t   len;
} rs_agent_chunk_node_t;

typedef struct {
    bool     active;
    uint32_t id;
    HANDLE   hf;
    bool     waiting_start_ack;
    uint64_t bytes_done;
    uint64_t bytes_total;
    char     filename[RS_PROFILE_CA_CAP];
    wchar_t  full_path[1024];
    uint64_t last_ui_notify_ms;
} rs_xfer_state_t;

struct rs_win_session {
    proven_allocator_t     alloc;
    HWND                   notify_hwnd;
    rs_profile_t           profile;
    bool                   allow_plaintext;
    char                   temp_password[256];
    volatile LONG          stop_req;
    volatile LONG          frame_pending;
    volatile LONG          cursor_pending;
    volatile LONG          abs_mouse;
    uint64_t               start_tick_ms;

    CRITICAL_SECTION       state_lock;
    rs_win_session_phase_t phase;
    wchar_t                status_msg[384];
    uint32_t               session_id;

    CRITICAL_SECTION       display_lock;
    rs_display_state_t     disp;
    rs_win_codec_ctx_t    *codec;

    CRITICAL_SECTION       cursor_lock;
    rs_cursor_state_t      cursor;

    CRITICAL_SECTION       input_lock;
    HANDLE                 input_event;
    rs_win_input_cmd_t     inp_q[RS_WIN_INP_Q_CAP];
    size_t                 inp_head;
    size_t                 inp_count;

    CRITICAL_SECTION       agent_lock;
    rs_global_settings_t   settings;
    bool                   agent_connected;
    bool                   agent_started;
    uint32_t               agent_server_tokens;
    uint32_t               agent_client_tokens_pending;
    uint32_t               agent_peer_caps;
    bool                   have_peer_caps;
    rs_vdagent_rx_t        agent_rx;
    rs_agent_chunk_node_t *tx_q;
    size_t                 tx_head;
    size_t                 tx_count;

    bool                   pending_mon_cfg;
    uint32_t               pending_mon_w;
    uint32_t               pending_mon_h;
    uint32_t               last_forced_w;
    uint32_t               last_forced_h;
    uint32_t               forced_attempts;
    uint64_t               last_forced_ms;

    char                  *host_clip_utf8;
    size_t                 host_clip_len;
    bool                   host_clip_grab_pending;
    char                  *guest_clip_utf8;
    size_t                 guest_clip_len;

    wchar_t                upload_q[RS_WIN_UPLOAD_Q_CAP][1024];
    size_t                 upload_head;
    size_t                 upload_count;
    bool                   cancel_xfers_req;
    uint32_t               next_xfer_id;
    rs_xfer_state_t        up;
    rs_xfer_state_t        dn;
    rs_win_xfer_info_t     xfer_snap;

    bool                   dn_prompt_pending;
    bool                   dn_prompt_decided;
    bool                   dn_prompt_accept;
    uint32_t               dn_prompt_id;
    uint64_t               dn_prompt_size;
    char                   dn_prompt_name[RS_PROFILE_CA_CAP];

    rs_spice_channel_t     main_ch;
    rs_spice_channel_t     disp_ch;
    rs_spice_channel_t     cur_ch;
    rs_spice_channel_t     inp_ch;
    volatile LONG          main_up;
    volatile LONG          disp_up;
    volatile LONG          cur_up;
    volatile LONG          inp_up;
    bool                   has_cur;
    bool                   has_inp;

    HANDLE                 main_th;
    HANDLE                 disp_th;
    HANDLE                 cur_th;
    HANDLE                 inp_th;
};

static void rs_sess_post_ui(rs_win_session_t *s, UINT msg, WPARAM wp, LPARAM lp) {
    if (s == nullptr || InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) return;
    EnterCriticalSection(&s->state_lock);
    HWND hwnd = s->notify_hwnd;
    LeaveCriticalSection(&s->state_lock);
    if (hwnd != nullptr && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)PostMessageW(hwnd, msg, wp, lp);
    }
}

static void rs_sess_set_status(
    rs_win_session_t *s,
    rs_win_session_phase_t phase,
    const wchar_t *msg) {
    EnterCriticalSection(&s->state_lock);
    s->phase = phase;
    if (msg != nullptr) {
        wcsncpy(s->status_msg, msg, 383u);
        s->status_msg[383] = L'\0';
    }
    HWND hwnd = s->notify_hwnd;
    LeaveCriticalSection(&s->state_lock);
    if (hwnd != nullptr && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)PostMessageW(hwnd, WM_APP_SESSION_STATE, (WPARAM)phase, 0);
    }
}

static void rs_sess_set_utf8_status(
    rs_win_session_t *s,
    rs_win_session_phase_t phase,
    const char *utf8_msg) {
    wchar_t wbuf[384] = { 0 };
    if (utf8_msg != nullptr && utf8_msg[0] != '\0') {
        (void)MultiByteToWideChar(CP_UTF8, 0, utf8_msg, -1, wbuf, 384);
        wbuf[383] = L'\0';
    }
    rs_sess_set_status(s, phase, wbuf);
}

static bool rs_load_ca_file(
    proven_allocator_t alloc,
    const char *ca_path,
    proven_mem_t *out_pem,
    DWORD *out_win_err) {
    *out_pem = (proven_mem_t){ 0 };
    if (out_win_err != nullptr) *out_win_err = 0u;
    if (ca_path == nullptr || ca_path[0] == '\0') return true;

    wchar_t wpath[RS_PROFILE_CA_CAP];
    int n = MultiByteToWideChar(CP_UTF8, 0, ca_path, -1, wpath, (int)RS_PROFILE_CA_CAP);
    if (n <= 0) {
        if (out_win_err != nullptr) *out_win_err = GetLastError();
        return false;
    }

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (out_win_err != nullptr) *out_win_err = GetLastError();
        return false;
    }

    LARGE_INTEGER fsz = { 0 };
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > (LONGLONG)RS_WIN_CA_MAX_BYTES) {
        if (out_win_err != nullptr) *out_win_err = ERROR_INVALID_DATA;
        CloseHandle(hf);
        return false;
    }

    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, (size_t)fsz.QuadPart, 1u);
    if (!proven_is_ok(mem.err)) {
        if (out_win_err != nullptr) *out_win_err = ERROR_OUTOFMEMORY;
        CloseHandle(hf);
        return false;
    }

    DWORD got = 0u;
    BOOL ok = ReadFile(hf, mem.value.ptr, (DWORD)fsz.QuadPart, &got, nullptr);
    DWORD rd_err = ok ? 0u : GetLastError();
    CloseHandle(hf);
    if (!ok || got != (DWORD)fsz.QuadPart) {
        if (out_win_err != nullptr) *out_win_err = rd_err;
        alloc.free_fn(alloc.ctx, mem.value.ptr);
        return false;
    }
    *out_pem = (proven_mem_t){ .ptr = mem.value.ptr, .size = mem.value.size };
    return true;
}

/* ---- Agent TX chunk queue (must be called under s->agent_lock) ---- */
typedef struct {
    rs_win_session_t *s;
} rs_chunk_push_ctx_t;

static size_t rs_vdagent_chunks_needed(size_t payload_size) {
    size_t wire = 20u + payload_size;
    size_t per = RS_VD_AGENT_MAX_DATA_SIZE - 4u; /* VDP chunk header is 4 bytes */
    if (wire == 0u) return 1u;
    return (wire + per - 1u) / per;
}

static proven_err_t rs_agent_push_chunk_locked_cb(void *vctx, proven_mem_view_t chunk_frame) {
    rs_chunk_push_ctx_t *ctx = (rs_chunk_push_ctx_t *)vctx;
    rs_win_session_t *s = ctx->s;
    if (s->tx_q == nullptr || s->tx_count >= RS_WIN_AGENT_TX_CAP) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    proven_result_mem_mut_t m = s->alloc.alloc_fn(s->alloc.ctx, chunk_frame.size, 8u);
    if (!proven_is_ok(m.err)) return m.err;
    memcpy(m.value.ptr, chunk_frame.ptr, chunk_frame.size);
    size_t tail = (s->tx_head + s->tx_count) % RS_WIN_AGENT_TX_CAP;
    s->tx_q[tail].bytes = m.value.ptr;
    s->tx_q[tail].len = chunk_frame.size;
    ++s->tx_count;
    return PROVEN_OK;
}

static proven_err_t rs_agent_queue_msg_locked(
    rs_win_session_t *s,
    uint32_t msg_type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    if (!s->agent_connected || s->tx_q == nullptr) return PROVEN_ERR_INVALID_STATE;
    size_t need = rs_vdagent_chunks_needed(payload.size);
    if (need > RS_WIN_AGENT_TX_CAP - s->tx_count) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    size_t saved_count = s->tx_count;
    rs_chunk_push_ctx_t ctx = { .s = s };
    proven_err_t err = rs_vdagent_chunk_message(
        msg_type, opaque, payload, rs_agent_push_chunk_locked_cb, &ctx);
    if (!proven_is_ok(err)) {
        while (s->tx_count > saved_count) {
            --s->tx_count;
            size_t tail = (s->tx_head + s->tx_count) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[tail].bytes != nullptr) {
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[tail].bytes);
                s->tx_q[tail] = (rs_agent_chunk_node_t){ 0 };
            }
        }
    }
    return err;
}

static void rs_agent_clear_tx_locked(rs_win_session_t *s) {
    if (s->tx_q != nullptr) {
        for (size_t i = 0u; i < s->tx_count; ++i) {
            size_t idx = (s->tx_head + i) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[idx].bytes != nullptr) {
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[idx].bytes);
                s->tx_q[idx] = (rs_agent_chunk_node_t){ 0 };
            }
        }
    }
    s->tx_head = 0u;
    s->tx_count = 0u;
    s->agent_client_tokens_pending = 0u;
    s->host_clip_grab_pending = false;
    s->dn_prompt_pending = false;
    s->dn_prompt_decided = false;
    s->dn_prompt_accept = false;
}

static uint32_t rs_client_agent_caps(const rs_global_settings_t *settings) {
    uint32_t caps = 0u;
    caps |= (1u << RS_VD_AGENT_CAP_MOUSE_STATE);
    caps |= (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG);
    caps |= (1u << RS_VD_AGENT_CAP_REPLY);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_BY_DEMAND);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
    caps |= (1u << RS_VD_AGENT_CAP_SPARSE_MONITORS_CONFIG);
    caps |= (1u << RS_VD_AGENT_CAP_CLIPBOARD_NO_RELEASE_ON_REGRAB);
    if (settings != nullptr && !settings->file_xfer_enabled) {
        caps |= (1u << RS_VD_AGENT_CAP_FILE_XFER_DISABLED);
    }
    return caps;
}

static void rs_agent_queue_caps_locked(rs_win_session_t *s, bool request) {
    uint8_t buf[8];
    if (proven_is_ok(rs_vdagent_encode_announce_caps(request, rs_client_agent_caps(&s->settings), buf))) {
        rs_agent_queue_msg_locked(s, RS_VD_AGENT_ANNOUNCE_CAPABILITIES, 0u,
                                  (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) });
    }
}

static void rs_agent_queue_mon_cfg_locked(rs_win_session_t *s, uint32_t w, uint32_t h) {
    uint8_t buf[28];
    if (proven_is_ok(rs_vdagent_encode_monitors_config(w, h, 32u, 0, 0, buf))) {
        rs_agent_queue_msg_locked(s, RS_VD_AGENT_MONITORS_CONFIG, 0u,
                                  (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) });
    }
}

static bool rs_agent_has_sel_locked(const rs_win_session_t *s) {
    return rs_vdagent_caps_has(&s->agent_peer_caps, 1u, RS_VD_AGENT_CAP_CLIPBOARD_SELECTION);
}

static void rs_agent_queue_xfer_status_locked(rs_win_session_t *s, uint32_t xid, uint32_t status) {
    uint8_t sbuf[8];
    if (proven_is_ok(rs_vdagent_encode_file_xfer_status(xid, status, sbuf))) {
        (void)rs_agent_queue_msg_locked(
            s, RS_VD_AGENT_FILE_XFER_STATUS, 0u,
            (proven_mem_view_t){ .ptr = sbuf, .size = sizeof(sbuf) });
    }
}

static void rs_xfer_update_snap_locked(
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
        rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
    }
}

static void rs_take_download_close_locked(
    rs_win_session_t *s,
    bool delete_partial,
    const char *status_msg,
    HANDLE *out_hf,
    wchar_t out_del_path[1024]) {
    if (out_hf != nullptr) *out_hf = INVALID_HANDLE_VALUE;
    if (out_del_path != nullptr) out_del_path[0] = L'\0';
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
        rs_xfer_update_snap_locked(s, false, false, id, fname, done, total, status_msg, true);
    }
}

static void rs_take_upload_close_locked(
    rs_win_session_t *s,
    const char *status_msg,
    HANDLE *out_hf) {
    if (out_hf != nullptr) *out_hf = INVALID_HANDLE_VALUE;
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
        rs_xfer_update_snap_locked(s, false, true, id, fname, done, total, status_msg, true);
    }
}

static void rs_close_download_locked(rs_win_session_t *s, bool delete_partial, const char *status_msg) {
    HANDLE hf = INVALID_HANDLE_VALUE;
    wchar_t del_path[1024] = { 0 };
    rs_take_download_close_locked(s, delete_partial, status_msg, &hf, del_path);
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    if (del_path[0] != L'\0') DeleteFileW(del_path);
}

static void rs_close_upload_locked(rs_win_session_t *s, const char *status_msg) {
    HANDLE hf = INVALID_HANDLE_VALUE;
    rs_take_upload_close_locked(s, status_msg, &hf);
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

static bool rs_resolve_download_dir_w(const rs_global_settings_t *settings, wchar_t *dir_w, size_t dir_cap) {
    if (dir_w == nullptr || dir_cap < 16u) return false;
    dir_w[0] = L'\0';
    if (settings != nullptr && settings->download_dir[0] != '\0') {
        int wn = MultiByteToWideChar(CP_UTF8, 0, settings->download_dir, -1, dir_w, (int)dir_cap);
        if (wn <= 0) return false;
        dir_w[dir_cap - 1u] = L'\0';
    } else {
        wchar_t exe_w[512] = { 0 };
        DWORD en = GetModuleFileNameW(nullptr, exe_w, 512u);
        if (en > 0u && en < 512u) {
            wchar_t *sl = wcsrchr(exe_w, L'\\');
            if (sl == nullptr) sl = wcsrchr(exe_w, L'/');
            if (sl != nullptr) *(sl + 1) = L'\0';
            int sn = _snwprintf(dir_w, dir_cap, L"%lsdownloads", exe_w);
            if (sn <= 0 || (size_t)sn >= dir_cap) return false;
        } else {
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
        }
    }
    if (!CreateDirectoryW(dir_w, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

static HANDLE rs_create_download_file_atomic(
    const rs_global_settings_t *settings,
    const char *safe_name_utf8,
    wchar_t *out_path,
    size_t out_cap) {
    if (safe_name_utf8 == nullptr || safe_name_utf8[0] == '\0' || out_path == nullptr || out_cap < 16u) {
        return INVALID_HANDLE_VALUE;
    }
    wchar_t dir_w[512] = { 0 };
    if (!rs_resolve_download_dir_w(settings, dir_w, 512u)) {
        return INVALID_HANDLE_VALUE;
    }

    wchar_t wname[260] = { 0 };
    if (MultiByteToWideChar(CP_UTF8, 0, safe_name_utf8, -1, wname, 260) <= 0) {
        return INVALID_HANDLE_VALUE;
    }

    size_t dlen = wcslen(dir_w);
    const wchar_t *sep = (dlen > 0u && (dir_w[dlen - 1u] == L'\\' || dir_w[dlen - 1u] == L'/')) ? L"" : L"\\";
    int n0 = _snwprintf(out_path, out_cap, L"%ls%ls%ls", dir_w, sep, wname);
    if (n0 > 0 && (size_t)n0 < out_cap) {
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
    } else {
        return INVALID_HANDLE_VALUE;
    }

    wchar_t *dot = wcsrchr(wname, L'.');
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
    }
    return INVALID_HANDLE_VALUE;
}

static proven_err_t rs_agent_on_msg_cb(
    void *vctx,
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    (void)opaque;
    rs_win_session_t *s = (rs_win_session_t *)vctx;

    switch (type) {
    case RS_VD_AGENT_ANNOUNCE_CAPABILITIES: {
        bool req = false;
        uint32_t pcaps = 0u;
        if (!proven_is_ok(rs_vdagent_parse_announce_caps(payload, &req, &pcaps))) break;
        bool want_force = false;
        uint32_t fw = 0u, fh = 0u;
        EnterCriticalSection(&s->agent_lock);
        s->agent_peer_caps = pcaps;
        s->have_peer_caps = true;
        if (req) rs_agent_queue_caps_locked(s, false);
        if (s->settings.force_resolution) {
            want_force = true;
            fw = s->settings.forced_width;
            fh = s->settings.forced_height;
            s->last_forced_w = fw;
            s->last_forced_h = fh;
            s->forced_attempts = 1u;
            s->last_forced_ms = GetTickCount64();
            rs_agent_queue_mon_cfg_locked(s, fw, fh);
        }
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_appendf_utf8("INFO", "[vdagent] Peer capabilities=0x%08x (selection=%u, lf=%u, mon_cfg=%u)",
                                (unsigned)pcaps,
                                (pcaps & (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION)) ? 1u : 0u,
                                (pcaps & (1u << RS_VD_AGENT_CAP_GUEST_LINEEND_LF)) ? 1u : 0u,
                                (pcaps & (1u << RS_VD_AGENT_CAP_MONITORS_CONFIG)) ? 1u : 0u);
        if (want_force) {
            rs_win_log_appendf_utf8("INFO", "[vdagent] Enforcing guest resolution %ux%u",
                                    (unsigned)fw, (unsigned)fh);
        }
        break;
    }

    case RS_VD_AGENT_CLIPBOARD_GRAB: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        uint32_t types[16];
        size_t ntypes = 0u;
        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST);
        if (allowed && proven_is_ok(rs_vdagent_parse_clipboard_grab(
                has_sel, payload, &sel, types, 16u, &ntypes)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
            bool has_utf8 = false;
            size_t lim = ntypes < 16u ? ntypes : 16u;
            for (size_t i = 0u; i < lim; ++i) {
                if (types[i] == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT) {
                    has_utf8 = true;
                    break;
                }
            }
            if (has_utf8) {
                uint8_t req_buf[8];
                size_t req_len = 0u;
                if (proven_is_ok(rs_vdagent_encode_clipboard_request(
                        has_sel, sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                        req_buf, sizeof(req_buf), &req_len))) {
                    rs_agent_queue_msg_locked(s, RS_VD_AGENT_CLIPBOARD_REQUEST, 0u,
                                              (proven_mem_view_t){ .ptr = req_buf, .size = req_len });
                }
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    case RS_VD_AGENT_CLIPBOARD_REQUEST: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        uint32_t rtype = RS_VD_AGENT_CLIPBOARD_NONE;
        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_HOST_TO_GUEST);
        if (allowed && proven_is_ok(rs_vdagent_parse_clipboard_request(has_sel, payload, &sel, &rtype)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD &&
            rtype == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT &&
            s->host_clip_utf8 != nullptr) {
            bool guest_crlf = rs_vdagent_caps_has(&s->agent_peer_caps, 1u, RS_VD_AGENT_CAP_GUEST_LINEEND_CRLF);
            proven_u8str_t norm = { 0 };
            proven_u8str_view_t src_v = {
                .ptr = (const uint8_t *)s->host_clip_utf8,
                .size = s->host_clip_len,
            };
            if (proven_is_ok(rs_vdagent_normalize_line_endings(s->alloc, src_v, guest_crlf, &norm))) {
                proven_u8str_view_t nv = proven_u8str_as_view(&norm);
                proven_mem_t cmsg = { 0 };
                if (proven_is_ok(rs_vdagent_encode_clipboard_data(
                        has_sel, sel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
                        (proven_mem_view_t){ .ptr = nv.ptr, .size = nv.size },
                        s->alloc, &cmsg))) {
                    rs_agent_queue_msg_locked(s, RS_VD_AGENT_CLIPBOARD, 0u, proven_mem_view_from_owned(cmsg));
                    s->alloc.free_fn(s->alloc.ctx, cmsg.ptr);
                }
                proven_u8str_destroy(s->alloc, &norm);
            }
        } else {
            proven_mem_t empty_msg = { 0 };
            if (proven_is_ok(rs_vdagent_encode_clipboard_data(
                    has_sel, sel, RS_VD_AGENT_CLIPBOARD_NONE,
                    (proven_mem_view_t){ 0 }, s->alloc, &empty_msg))) {
                rs_agent_queue_msg_locked(s, RS_VD_AGENT_CLIPBOARD, 0u, proven_mem_view_from_owned(empty_msg));
                s->alloc.free_fn(s->alloc.ctx, empty_msg.ptr);
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    case RS_VD_AGENT_CLIPBOARD: {
        uint8_t sel = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
        uint32_t ctype = RS_VD_AGENT_CLIPBOARD_NONE;
        proven_mem_view_t cdata = { 0 };
        bool notify_clip = false;
        size_t clen = 0u;
        EnterCriticalSection(&s->agent_lock);
        bool has_sel = rs_agent_has_sel_locked(s);
        rs_clipboard_mode_t cm = s->settings.clipboard_mode;
        bool allowed = (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST);
        if (allowed && proven_is_ok(rs_vdagent_parse_clipboard_data(has_sel, payload, &sel, &ctype, &cdata)) &&
            sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD &&
            ctype == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT &&
            cdata.size <= RS_WIN_CLIP_MAX_BYTES) {
            /* Strip optional trailing NULs sent by some agents before normalizing. */
            while (cdata.size > 0u && cdata.ptr[cdata.size - 1u] == 0u) {
                --cdata.size;
            }
            proven_u8str_t norm = { 0 };
            if (proven_is_ok(rs_vdagent_normalize_line_endings(
                    s->alloc, (proven_u8str_view_t){ .ptr = cdata.ptr, .size = cdata.size }, true, &norm))) {
                proven_u8str_view_t nv = proven_u8str_as_view(&norm);
                proven_result_mem_mut_t cm_res = s->alloc.alloc_fn(s->alloc.ctx, nv.size + 1u, 1u);
                if (proven_is_ok(cm_res.err)) {
                    if (nv.size > 0u) memcpy(cm_res.value.ptr, nv.ptr, nv.size);
                    cm_res.value.ptr[nv.size] = '\0';
                    if (s->guest_clip_utf8 != nullptr) s->alloc.free_fn(s->alloc.ctx, s->guest_clip_utf8);
                    s->guest_clip_utf8 = (char *)cm_res.value.ptr;
                    s->guest_clip_len = nv.size;
                    clen = nv.size;
                    notify_clip = true;
                }
                proven_u8str_destroy(s->alloc, &norm);
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        if (notify_clip) {
            rs_sess_post_ui(s, WM_APP_CLIPBOARD_DATA, 0, 0);
            rs_win_log_appendf_utf8("INFO", "[Clipboard] Received %zu bytes UTF-8 from guest", clen);
        }
        break;
    }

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
            wchar_t dl_path[1024] = { 0 };
            HANDLE hf = rs_create_download_file_atomic(&cfg_copy, fname, dl_path, 1024u);
            HANDLE close_extra = INVALID_HANDLE_VALUE;
            if (hf != INVALID_HANDLE_VALUE && fsize == 0u) {
                CloseHandle(hf);
                hf = INVALID_HANDLE_VALUE;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && !s->dn.active) {
                    reply_status = RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS;
                    rs_xfer_update_snap_locked(s, false, false, xid, fname, 0u, 0u, "Downloaded (0 B)", true);
                }
                rs_agent_queue_xfer_status_locked(s, xid, reply_status);
                LeaveCriticalSection(&s->agent_lock);
            } else {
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
                    reply_status = RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA;
                    rs_xfer_update_snap_locked(s, true, false, xid, fname, 0u, fsize, "Downloading...", true);
                } else {
                    close_extra = hf;
                    reply_status = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
                }
                rs_agent_queue_xfer_status_locked(s, xid, reply_status);
                LeaveCriticalSection(&s->agent_lock);
                if (close_extra != INVALID_HANDLE_VALUE) {
                    CloseHandle(close_extra);
                    DeleteFileW(dl_path);
                }
            }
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
            EnterCriticalSection(&s->agent_lock);
            if (s->dn.active && s->dn.id == xid) {
                failed = true;
                snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                total = s->dn.bytes_total;
                rs_take_download_close_locked(s, true, "Download error: size mismatch", &close_hf, del_path);
                rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
            }
            LeaveCriticalSection(&s->agent_lock);
            if (close_hf != INVALID_HANDLE_VALUE) CloseHandle(close_hf);
            if (del_path[0] != L'\0') DeleteFileW(del_path);
        } else {
            DWORD wrote = 0u;
            BOOL wok = (dview.size == 0u) ||
                       (WriteFile(hf, dview.ptr, (DWORD)dview.size, &wrote, nullptr) &&
                        wrote == (DWORD)dview.size);
            HANDLE close_hf = INVALID_HANDLE_VALUE;
            wchar_t del_path[1024] = { 0 };
            EnterCriticalSection(&s->agent_lock);
            if (s->dn.active && s->dn.id == xid) {
                if (!wok) {
                    failed = true;
                    snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                    total = s->dn.bytes_total;
                    rs_take_download_close_locked(s, true, "Download error: disk write failed", &close_hf, del_path);
                    rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                } else {
                    s->dn.bytes_done += dview.size;
                    if (s->dn.bytes_done >= s->dn.bytes_total) {
                        finished = true;
                        snprintf(fname, sizeof(fname), "%s", s->dn.filename);
                        total = s->dn.bytes_total;
                        rs_take_download_close_locked(s, false, "Download complete", &close_hf, del_path);
                        rs_agent_queue_xfer_status_locked(s, xid, RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS);
                    } else {
                        rs_xfer_update_snap_locked(s, true, false, xid, s->dn.filename,
                                                   s->dn.bytes_done, s->dn.bytes_total,
                                                   "Downloading...", false);
                    }
                }
            }
            LeaveCriticalSection(&s->agent_lock);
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

        EnterCriticalSection(&s->agent_lock);
        if (s->up.active && s->up.id == xid) {
            if (st == RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
                s->up.waiting_start_ack = false;
                rs_xfer_update_snap_locked(s, true, true, xid, s->up.filename,
                                           s->up.bytes_done, s->up.bytes_total,
                                           "Uploading...", true);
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
                rs_close_upload_locked(s, msg);
            }
        } else if (s->dn.active && s->dn.id == xid && st != RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA) {
            lvl = "WARN";
            snprintf(log_line, sizeof(log_line), "[Xfer] Download id=%u \"%s\": %s",
                     (unsigned)xid, s->dn.filename, rs_vdagent_xfer_status_name(st));
            rs_close_download_locked(s, st != RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS,
                                     rs_vdagent_xfer_status_name(st));
        }
        LeaveCriticalSection(&s->agent_lock);

        if (log_line[0] != '\0') {
            rs_win_log_append_utf8(lvl, log_line);
        }
        break;
    }

    default:
        break;
    }
    return PROVEN_OK;
}

typedef struct {
    rs_win_session_t *s;
    rs_inputs_state_t *ist;
    bool              in_list;
    uint16_t          last_msg_type;
} rs_win_ch_ctx_t;

static proven_err_t rs_cur_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);
static proven_err_t rs_inp_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);
static proven_err_t rs_main_dispatch_one(rs_win_ch_ctx_t *ctx, uint16_t msg_type, proven_mem_view_t body);

static proven_err_t rs_cur_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_cur_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_inp_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_inp_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_main_list_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    return rs_main_dispatch_one((rs_win_ch_ctx_t *)vctx, sub_type, sub_body);
}

static proven_err_t rs_cur_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_cur_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->cur_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;

    EnterCriticalSection(&s->cursor_lock);
    err = rs_cursor_handle_msg(&s->cursor, msg_type, body);
    LeaveCriticalSection(&s->cursor_lock);
    if (proven_is_ok(err) && InterlockedExchange(&s->cursor_pending, 1) == 0) {
        rs_sess_post_ui(s, WM_APP_CURSOR_READY, 0, 0);
    }
    return err;
}

static proven_err_t rs_inp_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_inp_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->inp_ch, &hdr, body, proven_net_deadline_in(1000u), &handled);
    if (!proven_is_ok(err) || handled) return err;
    return rs_inputs_handle_msg(ctx->ist, msg_type, body);
}

static proven_err_t rs_main_dispatch_one(
    rs_win_ch_ctx_t *ctx,
    uint16_t msg_type,
    proven_mem_view_t body) {
    rs_win_session_t *s = ctx->s;
    if (msg_type == RS_SPICE_MSG_LIST) {
        if (ctx->in_list) return PROVEN_ERR_INVALID_FORMAT;
        ctx->in_list = true;
        proven_err_t err = rs_spice_dispatch_msg_list(body, rs_main_list_cb, ctx);
        ctx->in_list = false;
        return err;
    }
    rs_spice_msg_hdr_t hdr = { .type = msg_type, .size = (uint32_t)body.size };
    bool handled = false;
    proven_err_t err = rs_spice_channel_handle_common(
        &s->main_ch, &hdr, body, proven_net_deadline_in(2000u), &handled);
    if (!proven_is_ok(err) || handled) return err;

    switch (msg_type) {
    case RS_SPICE_MSG_MAIN_MOUSE_MODE:
        if (body.size >= 8u) {
            uint32_t cur_mode = rs_get_u32_le(body.ptr + 4u);
            InterlockedExchange(&s->abs_mouse, (cur_mode == 2u) ? 1 : 0);
        }
        break;

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED:
        EnterCriticalSection(&s->agent_lock);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_append_utf8("INFO", "[vdagent] Connected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS:
        EnterCriticalSection(&s->agent_lock);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        if (body.size >= 4u) {
            s->agent_server_tokens = rs_get_u32_le(body.ptr);
        }
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        rs_win_log_appendf_utf8("INFO", "[vdagent] Connected (tokens=%u)",
                                (unsigned)((body.size >= 4u) ? rs_get_u32_le(body.ptr) : 0u));
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;

    case RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED: {
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        EnterCriticalSection(&s->agent_lock);
        s->agent_connected = false;
        s->agent_started = false;
        s->have_peer_caps = false;
        s->agent_peer_caps = 0u;
        s->agent_server_tokens = 0u;
        rs_agent_clear_tx_locked(s);
        rs_take_upload_close_locked(s, "Agent disconnected", &up_hf);
        rs_take_download_close_locked(s, true, "Agent disconnected", &dn_hf, dn_del);
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        rs_win_log_append_utf8("INFO", "[vdagent] Disconnected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;
    }

    case RS_SPICE_MSG_MAIN_AGENT_TOKEN:
        if (body.size >= 4u) {
            uint32_t tok = rs_get_u32_le(body.ptr);
            EnterCriticalSection(&s->agent_lock);
            if (UINT32_MAX - s->agent_server_tokens >= tok) {
                s->agent_server_tokens += tok;
            } else {
                s->agent_server_tokens = UINT32_MAX;
            }
            LeaveCriticalSection(&s->agent_lock);
        }
        break;

    case RS_SPICE_MSG_MAIN_AGENT_DATA: {
        proven_err_t aerr = rs_vdagent_rx_feed(&s->agent_rx, body, rs_agent_on_msg_cb, s);
        if (!proven_is_ok(aerr)) {
            rs_win_log_appendf_utf8("WARN", "[vdagent] Stream parse reset (%s)", proven_err_name(aerr));
        }
        EnterCriticalSection(&s->agent_lock);
        ++s->agent_client_tokens_pending;
        LeaveCriticalSection(&s->agent_lock);
        break;
    }

    default:
        break;
    }
    return PROVEN_OK;
}

static proven_err_t rs_main_service_agent_tx(rs_win_session_t *s) {
    proven_net_deadline_t dl = proven_net_deadline_in(2000u);

    /* 1. Start agent token negotiation & announce caps if newly connected */
    bool need_start = false;
    uint32_t send_client_tokens = 0u;
    EnterCriticalSection(&s->agent_lock);
    if (s->agent_connected && !s->agent_started) {
        s->agent_started = true;
        need_start = true;
        rs_agent_queue_caps_locked(s, true);
    }
    if (s->agent_connected && s->agent_client_tokens_pending >= 4u) {
        send_client_tokens = s->agent_client_tokens_pending;
        s->agent_client_tokens_pending = 0u;
    }
    LeaveCriticalSection(&s->agent_lock);

    if (need_start) {
        uint8_t st_buf[4];
        rs_put_u32_le(st_buf, 32u); /* Initial client token budget */
        proven_err_t err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_START,
            (proven_mem_view_t){ .ptr = st_buf, .size = sizeof(st_buf) }, dl);
        if (!proven_is_ok(err)) return err;
    }
    if (send_client_tokens > 0u) {
        uint8_t tk_buf[4];
        rs_put_u32_le(tk_buf, send_client_tokens);
        proven_err_t err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_TOKEN,
            (proven_mem_view_t){ .ptr = tk_buf, .size = sizeof(tk_buf) }, dl);
        if (!proven_is_ok(err)) return err;
    }

    /* 2. Materialize cancellations, download prompt response, monitors, clipboard grab, uploads */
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

    EnterCriticalSection(&s->agent_lock);
    if (s->cancel_xfers_req) {
        s->cancel_xfers_req = false;
        s->upload_count = 0u;
        s->upload_head = 0u;
        if (s->up.active) {
            rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
            rs_take_upload_close_locked(s, "Cancelled", &cancel_up_hf);
        }
        if (s->dn.active) {
            rs_agent_queue_xfer_status_locked(s, s->dn.id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
            rs_take_download_close_locked(s, true, "Cancelled", &cancel_dn_hf, cancel_dn_del);
        }
        if (s->dn_prompt_pending) {
            s->dn_prompt_pending = false;
            s->dn_prompt_decided = false;
            rs_agent_queue_xfer_status_locked(s, s->dn_prompt_id, RS_VD_AGENT_FILE_XFER_STATUS_CANCELLED);
        }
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
        if (s->pending_mon_cfg) {
            s->pending_mon_cfg = false;
            rs_agent_queue_mon_cfg_locked(s, s->pending_mon_w, s->pending_mon_h);
        }
        if (s->host_clip_grab_pending) {
            s->host_clip_grab_pending = false;
            bool has_sel = rs_agent_has_sel_locked(s);
            uint32_t tlist[1] = { RS_VD_AGENT_CLIPBOARD_UTF8_TEXT };
            uint8_t gbuf[8];
            size_t glen = 0u;
            if (proven_is_ok(rs_vdagent_encode_clipboard_grab(
                    has_sel, RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD,
                    tlist, 1u, gbuf, sizeof(gbuf), &glen))) {
                (void)rs_agent_queue_msg_locked(
                    s, RS_VD_AGENT_CLIPBOARD_GRAB, 0u,
                    (proven_mem_view_t){ .ptr = gbuf, .size = glen });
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
                pump_up_hf = s->up.hf;
                s->up.hf = INVALID_HANDLE_VALUE;
                rs_xfer_update_snap_locked(s, true, true, s->up.id, s->up.filename,
                                           s->up.bytes_done, s->up.bytes_total,
                                           "Waiting for guest confirmation...", true);
            }
        }
    }
    LeaveCriticalSection(&s->agent_lock);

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
            wchar_t dl_path[1024] = { 0 };
            HANDLE hf = rs_create_download_file_atomic(&prompt_cfg, prompt_name, dl_path, 1024u);
            uint32_t st = RS_VD_AGENT_FILE_XFER_STATUS_ERROR;
            if (hf != INVALID_HANDLE_VALUE && prompt_size == 0u) {
                CloseHandle(hf);
                hf = INVALID_HANDLE_VALUE;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && !s->dn.active) {
                    st = RS_VD_AGENT_FILE_XFER_STATUS_SUCCESS;
                    rs_xfer_update_snap_locked(s, false, false, prompt_id, prompt_name, 0u, 0u, "Downloaded (0 B)", true);
                }
                rs_agent_queue_xfer_status_locked(s, prompt_id, st);
                LeaveCriticalSection(&s->agent_lock);
            } else {
                HANDLE close_extra = INVALID_HANDLE_VALUE;
                EnterCriticalSection(&s->agent_lock);
                if (hf != INVALID_HANDLE_VALUE && s->agent_connected && !s->dn.active) {
                    s->dn.active = true;
                    s->dn.id = prompt_id;
                    s->dn.hf = hf;
                    s->dn.bytes_done = 0u;
                    s->dn.bytes_total = prompt_size;
                    strncpy(s->dn.filename, prompt_name, sizeof(s->dn.filename) - 1u);
                    s->dn.filename[sizeof(s->dn.filename) - 1u] = '\0';
                    wcsncpy(s->dn.full_path, dl_path, 1023u);
                    s->dn.full_path[1023] = L'\0';
                    st = RS_VD_AGENT_FILE_XFER_STATUS_CAN_SEND_DATA;
                    rs_xfer_update_snap_locked(s, true, false, prompt_id, prompt_name, 0u, prompt_size, "Downloading...", true);
                } else {
                    close_extra = hf;
                }
                rs_agent_queue_xfer_status_locked(s, prompt_id, st);
                LeaveCriticalSection(&s->agent_lock);
                if (close_extra != INVALID_HANDLE_VALUE) {
                    CloseHandle(close_extra);
                    DeleteFileW(dl_path);
                }
            }
            rs_win_log_appendf_utf8("INFO", "[Xfer] Download id=%u \"%s\" (%llu B) -> %s",
                                    (unsigned)prompt_id, prompt_name, (unsigned long long)prompt_size,
                                    rs_vdagent_xfer_status_name(st));
        }
    }

    char started_up_name[RS_PROFILE_CA_CAP] = { 0 };
    uint64_t started_up_size = 0u;
    uint32_t started_up_id = 0u;
    bool did_start_up = false;
    if (try_open_upload) {
        HANDLE hf = CreateFileW(up_wpath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER fsz = { 0 };
            const wchar_t *base = wcsrchr(up_wpath, L'\\');
            if (base == nullptr) base = wcsrchr(up_wpath, L'/');
            base = (base != nullptr) ? (base + 1) : up_wpath;
            char utf8_name[260] = { 0 };
            char safe_name[RS_PROFILE_CA_CAP] = { 0 };
            int un = WideCharToMultiByte(CP_UTF8, 0, base, -1, utf8_name, sizeof(utf8_name), nullptr, nullptr);
            if (GetFileSizeEx(hf, &fsz) && fsz.QuadPart >= 0 && un > 0 &&
                proven_is_ok(rs_vdagent_sanitize_filename(
                    proven_u8str_view_from_cstr(utf8_name), safe_name, sizeof(safe_name)))) {
                uint8_t sbuf[384];
                size_t slen = 0u;
                uint32_t xid = 0u;
                bool keep_open = false;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && !s->up.active) {
                    xid = ++s->next_xfer_id;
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
                        rs_xfer_update_snap_locked(s, true, true, xid, safe_name, 0u, s->up.bytes_total,
                                                   "Starting upload...", true);
                        did_start_up = true;
                        started_up_id = xid;
                        started_up_size = s->up.bytes_total;
                        snprintf(started_up_name, sizeof(started_up_name), "%s", safe_name);
                        keep_open = true;
                    }
                }
                LeaveCriticalSection(&s->agent_lock);
                if (!keep_open) CloseHandle(hf);
            } else {
                CloseHandle(hf);
            }
        }
    }

    if (pump_up_hf != INVALID_HANDLE_VALUE && pump_to_read > 0u) {
        uint8_t rbuf[RS_WIN_XFER_CHUNK];
        DWORD got = 0u;
        BOOL rok = ReadFile(pump_up_hf, rbuf, pump_to_read, &got, nullptr);
        HANDLE close_hf = INVALID_HANDLE_VALUE;
        bool up_read_failed = false;
        EnterCriticalSection(&s->agent_lock);
        if (s->up.active && s->up.hf == pump_up_hf) {
            if (rok && got > 0u) {
                proven_mem_t dmsg = { 0 };
                proven_err_t qerr = rs_vdagent_encode_file_xfer_data(
                    s->up.id, (proven_mem_view_t){ .ptr = rbuf, .size = got },
                    s->alloc, &dmsg);
                if (proven_is_ok(qerr)) {
                    qerr = rs_agent_queue_msg_locked(
                        s, RS_VD_AGENT_FILE_XFER_DATA, 0u, proven_mem_view_from_owned(dmsg));
                    s->alloc.free_fn(s->alloc.ctx, dmsg.ptr);
                }
                if (!proven_is_ok(qerr)) {
                    up_read_failed = true;
                    rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                    rs_take_upload_close_locked(s, "Upload error: queue failed", &close_hf);
                } else {
                    s->up.bytes_done += got;
                    bool done = (s->up.bytes_done >= s->up.bytes_total);
                    rs_xfer_update_snap_locked(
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
                    rs_xfer_update_snap_locked(s, true, true, s->up.id, s->up.filename,
                                               s->up.bytes_done, s->up.bytes_total,
                                               "Waiting for guest confirmation...", true);
                } else {
                    up_read_failed = true;
                    rs_agent_queue_xfer_status_locked(s, s->up.id, RS_VD_AGENT_FILE_XFER_STATUS_ERROR);
                    rs_take_upload_close_locked(s, "Upload error: read failed", &close_hf);
                }
            }
        }
        LeaveCriticalSection(&s->agent_lock);
        if (close_hf != INVALID_HANDLE_VALUE) CloseHandle(close_hf);
        if (up_read_failed) {
            rs_win_log_append_utf8("ERROR", "[Xfer] Upload aborted due to read/queue error");
        }
    }

    if (did_start_up) {
        rs_win_log_appendf_utf8("INFO", "[Xfer] Upload start id=%u \"%s\" (%llu B)",
                                (unsigned)started_up_id, started_up_name, (unsigned long long)started_up_size);
    }

    /* 3. Flush queued agent chunks paced by agent_server_tokens */
    for (int burst = 0; burst < 16 && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0; ++burst) {
        rs_agent_chunk_node_t node = { 0 };
        EnterCriticalSection(&s->agent_lock);
        if (s->agent_connected && s->tx_count > 0u && s->agent_server_tokens > 0u) {
            node = s->tx_q[s->tx_head];
            s->tx_q[s->tx_head] = (rs_agent_chunk_node_t){ 0 };
            s->tx_head = (s->tx_head + 1u) % RS_WIN_AGENT_TX_CAP;
            --s->tx_count;
            --s->agent_server_tokens;
        }
        LeaveCriticalSection(&s->agent_lock);
        if (node.bytes == nullptr) break;
        proven_err_t werr = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_AGENT_DATA,
            (proven_mem_view_t){ .ptr = node.bytes, .size = node.len }, dl);
        s->alloc.free_fn(s->alloc.ctx, node.bytes);
        if (!proven_is_ok(werr)) return werr;
    }
    return PROVEN_OK;
}

static DWORD WINAPI rs_disp_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_codec_ctx_t *codec = nullptr;
    if (proven_is_ok(rs_win_codec_create(&codec)) && codec != nullptr) {
        EnterCriticalSection(&s->display_lock);
        s->codec = codec;
        s->disp.decode_jpeg_fn = rs_win_decode_jpeg;
        s->disp.decode_video_fn = rs_win_decode_video;
        s->disp.cb_ctx = codec;
        LeaveCriticalSection(&s->display_lock);
    }

    EnterCriticalSection(&s->agent_lock);
    rs_spice_image_compression_t pref_comp = s->settings.preferred_compression;
    LeaveCriticalSection(&s->agent_lock);

    proven_net_deadline_t dl = proven_net_deadline_in(4000u);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        (void)rs_spice_display_send_preferred_compression(&s->disp_ch, (uint8_t)pref_comp, dl);
    }
    (void)rs_spice_display_send_init(
        &s->disp_ch, 1u, 16u * 1024u * 1024u, 1u, 0, dl);

    proven_err_t disp_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint8_t err_img_type = 0xffu;
    uint32_t err_msg_size = 0u;
    uint32_t last_w = 0u, last_h = 0u;
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->disp_ch, s->alloc, 50u, 15000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            disp_err = err;
            err_stage = "recv";
            break;
        }

        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->disp_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(3000u), &handled);
        if (!proven_is_ok(err)) {
            err_stage = "common";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
        } else if (!handled) {
            bool size_changed = false;
            EnterCriticalSection(&s->display_lock);
            err = rs_display_handle_msg(&s->disp, hdr.type, proven_mem_view_from_owned(body));
            if (proven_is_ok(err)) {
                const rs_surface_t *prim = rs_display_primary(&s->disp);
                uint32_t cw = (prim != nullptr) ? prim->width : 0u;
                uint32_t ch = (prim != nullptr) ? prim->height : 0u;
                if (cw != last_w || ch != last_h) {
                    last_w = cw;
                    last_h = ch;
                    size_changed = true;
                }
            } else {
                err_stage = "decode";
                err_msg_type = (s->disp.stats.last_error_msg_type != 0u)
                    ? s->disp.stats.last_error_msg_type
                    : hdr.type;
                err_img_type = s->disp.stats.last_error_img_type;
                err_msg_size = hdr.size;
            }
            LeaveCriticalSection(&s->display_lock);
            if (proven_is_ok(err) && size_changed && last_w > 0u && last_h > 0u) {
                rs_win_log_appendf_utf8("INFO", "[Display] Primary surface %ux%u",
                                        (unsigned)last_w, (unsigned)last_h);
                /* Check forced guest resolution enforcement (capped attempts + cooldown) */
                bool retry_force = false;
                uint32_t fw = 0u, fh = 0u;
                EnterCriticalSection(&s->agent_lock);
                if (s->agent_connected && s->settings.force_resolution) {
                    fw = s->settings.forced_width;
                    fh = s->settings.forced_height;
                    if (last_w == fw && last_h == fh) {
                        s->forced_attempts = 0u;
                    } else {
                        uint64_t now = GetTickCount64();
                        if (fw != s->last_forced_w || fh != s->last_forced_h) {
                            s->last_forced_w = fw;
                            s->last_forced_h = fh;
                            s->forced_attempts = 0u;
                        }
                        if (s->forced_attempts < 3u && (now - s->last_forced_ms) >= 2000u) {
                            ++s->forced_attempts;
                            s->last_forced_ms = now;
                            s->pending_mon_w = fw;
                            s->pending_mon_h = fh;
                            s->pending_mon_cfg = true;
                            retry_force = true;
                        }
                    }
                }
                LeaveCriticalSection(&s->agent_lock);
                if (retry_force) {
                    rs_win_log_appendf_utf8("INFO", "[vdagent] Re-sending forced resolution %ux%u",
                                            (unsigned)fw, (unsigned)fh);
                }
            }
            if (proven_is_ok(err)) {
                if (size_changed) {
                    rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
                }
                if (InterlockedExchange(&s->frame_pending, 1) == 0) {
                    rs_sess_post_ui(s, WM_APP_FRAME_READY, 0, 0);
                }
            }
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            disp_err = err;
            if (err_msg_type == 0u) {
                err_msg_type = hdr.type;
                err_msg_size = hdr.size;
            }
            break;
        }
    }

    if (!proven_is_ok(disp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        char emsg[384];
        if (err_msg_type != 0u && err_img_type != 0xffu) {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s failed on %s (msg=%u, img=%s(%u), size=%u bytes): %s [%s]",
                     err_stage,
                     rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg_type),
                     (unsigned)err_msg_type,
                     rs_spice_image_type_name(err_img_type),
                     (unsigned)err_img_type,
                     (unsigned)err_msg_size,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        } else if (err_msg_type != 0u) {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s failed on %s (msg=%u, size=%u bytes): %s [%s]",
                     err_stage,
                     rs_spice_msg_name(RS_SPICE_CH_DISPLAY, err_msg_type),
                     (unsigned)err_msg_type,
                     (unsigned)err_msg_size,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        } else {
            snprintf(emsg, sizeof(emsg),
                     "[Display] %s stream error: %s [%s]",
                     err_stage,
                     proven_err_message(disp_err),
                     proven_err_name(disp_err));
        }
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->stop_req, 1);
        if (s->input_event != nullptr) SetEvent(s->input_event);
    }

    EnterCriticalSection(&s->display_lock);
    s->disp.decode_jpeg_fn = nullptr;
    s->disp.decode_video_fn = nullptr;
    s->disp.cb_ctx = nullptr;
    rs_win_codec_ctx_t *old_c = s->codec;
    s->codec = nullptr;
    LeaveCriticalSection(&s->display_lock);
    if (old_c != nullptr) rs_win_codec_destroy(old_c);
    InterlockedExchange(&s->disp_up, 0);
    return 0u;
}

static DWORD WINAPI rs_cursor_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_ch_ctx_t ctx = { .s = s };
    proven_err_t cur_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err = rs_spice_channel_poll_msg(
            &s->cur_ch, s->alloc, 50u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            cur_err = err;
            err_stage = "recv";
            break;
        }

        err = rs_cur_dispatch_one(&ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            cur_err = err;
            err_stage = "handle";
            err_msg_type = hdr.type;
            err_msg_size = hdr.size;
            break;
        }
    }
    if (!proven_is_ok(cur_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Cursor] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_CURSOR, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(cur_err),
            proven_err_name(cur_err));
    }
    InterlockedExchange(&s->cur_up, 0);
    return 0u;
}

static proven_err_t rs_inp_exec_cmd(
    rs_win_session_t *s,
    rs_input_tracker_t *trk,
    const rs_win_input_cmd_t *cmd) {
    proven_net_deadline_t dl = proven_net_deadline_in(1000u);
    switch (cmd->kind) {
    case RS_INP_CMD_KEY_DOWN:
        rs_input_tracker_on_key(trk, cmd->u1, true);
        return rs_inputs_send_key_down(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_KEY_UP:
        rs_input_tracker_on_key(trk, cmd->u1, false);
        return rs_inputs_send_key_up(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_KEY_MODIFIERS:
        return rs_inputs_send_key_modifiers(&s->inp_ch, cmd->u1, dl);
    case RS_INP_CMD_MOUSE_POS:
        return rs_inputs_send_mouse_position(&s->inp_ch, cmd->u1, cmd->u2, trk->mouse_buttons_mask, cmd->u8, dl);
    case RS_INP_CMD_MOUSE_MOTION:
        return rs_inputs_send_mouse_motion(&s->inp_ch, cmd->dx, cmd->dy, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_MOUSE_PRESS:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, true);
        return rs_inputs_send_mouse_press(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_MOUSE_RELEASE:
        rs_input_tracker_on_mouse_button(trk, cmd->u8, false);
        return rs_inputs_send_mouse_release(&s->inp_ch, cmd->u8, trk->mouse_buttons_mask, dl);
    case RS_INP_CMD_CTRL_ALT_DEL:
        return rs_inputs_send_ctrl_alt_del(&s->inp_ch, dl);
    case RS_INP_CMD_RELEASE_ALL:
        return rs_input_tracker_release_all(trk, &s->inp_ch, dl);
    default:
        return PROVEN_OK;
    }
}

static DWORD WINAPI rs_inp_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_inputs_state_t ist;
    rs_inputs_state_init(&ist);
    rs_input_tracker_t trk;
    rs_input_tracker_init(&trk);

    proven_err_t inp_err = PROVEN_OK;
    const char *err_stage = "recv";
    uint16_t err_msg_type = 0u;
    uint32_t err_msg_size = 0u;

    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        (void)WaitForSingleObject(s->input_event, 10u);

        while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
            rs_win_input_cmd_t cmd;
            bool has = false;
            EnterCriticalSection(&s->input_lock);
            if (s->inp_count > 0u) {
                cmd = s->inp_q[s->inp_head];
                s->inp_head = (s->inp_head + 1u) % RS_WIN_INP_Q_CAP;
                --s->inp_count;
                has = true;
            }
            LeaveCriticalSection(&s->input_lock);
            if (!has) break;
            proven_err_t werr = rs_inp_exec_cmd(s, &trk, &cmd);
            if (!proven_is_ok(werr)) {
                inp_err = werr;
                err_stage = "send";
                goto inp_done;
            }
        }

        if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) break;

        rs_win_ch_ctx_t inp_ctx = { .s = s, .ist = &ist };
        for (int burst = 0; burst < 4; ++burst) {
            rs_spice_msg_hdr_t hdr;
            proven_mem_t body;
            proven_err_t err = rs_spice_channel_poll_msg(
                &s->inp_ch, s->alloc, 5u, 1000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                inp_err = err;
                err_stage = "recv";
                goto inp_done;
            }
            err = rs_inp_dispatch_one(&inp_ctx, hdr.type, proven_mem_view_from_owned(body));
            if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
            if (!proven_is_ok(err)) {
                inp_err = err;
                err_stage = "handle";
                err_msg_type = hdr.type;
                err_msg_size = hdr.size;
                goto inp_done;
            }
        }
    }

inp_done:
    if (!proven_is_ok(inp_err) && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "WARN",
            "[Inputs] %s error on %s (msg=%u, size=%u): %s [%s]",
            err_stage,
            rs_spice_msg_name(RS_SPICE_CH_INPUTS, err_msg_type),
            (unsigned)err_msg_type,
            (unsigned)err_msg_size,
            proven_err_message(inp_err),
            proven_err_name(inp_err));
    }
    if (proven_is_ok(inp_err)) {
        (void)rs_input_tracker_release_all(&trk, &s->inp_ch, proven_net_deadline_in(250u));
    }
    InterlockedExchange(&s->inp_up, 0);
    return 0u;
}

static DWORD WINAPI rs_main_thread_fn(LPVOID param) {
    rs_win_session_t *s = (rs_win_session_t *)param;
    rs_win_log_appendf_utf8(
        "INFO",
        "Connecting to %s:%u (TLS=%s, CA=%s)",
        s->profile.host,
        (unsigned)s->profile.port,
        s->profile.use_tls ? "on" : "off",
        (s->profile.ca_path[0] != '\0') ? s->profile.ca_path : "<system>");

    proven_mem_t ca_pem = { 0 };
    if (s->profile.use_tls && s->profile.ca_path[0] != '\0') {
        DWORD ca_werr = 0u;
        if (!rs_load_ca_file(s->alloc, s->profile.ca_path, &ca_pem, &ca_werr)) {
            proven_mem_wipe((proven_mem_mut_t){
                .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
            });
            char emsg[384];
            snprintf(emsg, sizeof(emsg),
                     "[TLS] Failed to read CA file \"%s\" (Win32 error %lu)",
                     s->profile.ca_path, (unsigned long)ca_werr);
            emsg[sizeof(emsg) - 1u] = '\0';
            rs_win_log_append_utf8("ERROR", emsg);
            rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
            return 0u;
        }
    }

    rs_spice_diag_t diag = { 0 };
    rs_spice_connect_options_t opt = {
        .host = proven_u8str_view_from_cstr(s->profile.host),
        .port = s->profile.port,
        .password = proven_u8str_view_from_cstr(s->temp_password),
        .connection_id = 0u,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0u,
        .channel_caps = (1u << RS_SPICE_MAIN_CAP_AGENT_CONNECTED_TOKENS),
        .timeout_ms = 5000u,
        .use_tls = s->profile.use_tls,
        .allow_insecure_plaintext = s->allow_plaintext,
        .ca_pem = proven_mem_view_from_owned(ca_pem),
        .tls_hostname = proven_u8str_view_from_cstr(s->profile.host),
        .diag = &diag,
    };

    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    proven_err_t err = rs_spice_channel_connect(s->alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        char dmsg[384];
        rs_spice_format_diag(&diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        return 0u;
    }
    InterlockedExchange(&s->main_up, 1);

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Connected to %s:%u (mini_header=%u, common_caps=0x%x)",
        s->profile.host,
        (unsigned)s->profile.port,
        s->main_ch.mini_header ? 1u : 0u,
        (unsigned)s->main_ch.common_caps);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_main_init_t minit = { 0 };
    bool got_init = false;
    uint16_t init_last_type = 0u;
    uint32_t init_last_size = 0u;
    proven_err_t init_err = PROVEN_OK;
    proven_net_deadline_t dl = proven_net_deadline_in(5000u);
    for (int step = 0; step < 16 && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_read_msg(&s->main_ch, s->alloc, dl, &hdr, &body);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        init_last_type = hdr.type;
        init_last_size = hdr.size;
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &s->main_ch, &hdr, proven_mem_view_from_owned(body), dl, &handled);
        if (proven_is_ok(err) && !handled && hdr.type == RS_SPICE_MSG_MAIN_INIT) {
            err = rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit);
            got_init = proven_is_ok(err);
        }
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        if (got_init) break;
    }

    if (!got_init || minit.session_id == 0u) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        char emsg[384];
        if (!proven_is_ok(init_err)) {
            snprintf(emsg, sizeof(emsg),
                     "[Main] Failed waiting for MAIN_INIT (last=%s msg=%u size=%u): %s [%s]",
                     rs_spice_msg_name(RS_SPICE_CH_MAIN, init_last_type),
                     (unsigned)init_last_type,
                     (unsigned)init_last_size,
                     proven_err_message(init_err),
                     proven_err_name(init_err));
        } else {
            snprintf(emsg, sizeof(emsg),
                     "[Main] Handshake missing MAIN_INIT (session_id=0x%x, last=%s msg=%u)",
                     (unsigned)minit.session_id,
                     rs_spice_msg_name(RS_SPICE_CH_MAIN, init_last_type),
                     (unsigned)init_last_type);
        }
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    EnterCriticalSection(&s->state_lock);
    s->session_id = minit.session_id;
    LeaveCriticalSection(&s->state_lock);

    if (minit.agent_connected != 0u) {
        EnterCriticalSection(&s->agent_lock);
        s->agent_connected = true;
        s->agent_started = false;
        s->agent_server_tokens = minit.agent_tokens;
        LeaveCriticalSection(&s->agent_lock);
    }

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Initialized (session_id=0x%x, mouse_mode=%u, agent=%u, tokens=%u)",
        (unsigned)minit.session_id,
        (unsigned)minit.current_mouse_mode,
        (unsigned)minit.agent_connected,
        (unsigned)minit.agent_tokens);

    InterlockedExchange(&s->abs_mouse, (minit.current_mouse_mode == 2u) ? 1 : 0);
    if (minit.current_mouse_mode != 2u && (minit.supported_mouse_modes & 2u) != 0u) {
        uint8_t mm_req[4];
        rs_put_u32_le(mm_req, 2u);
        (void)rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
            (proven_mem_view_t){ .ptr = mm_req, .size = 4u }, dl);
    }
    (void)rs_spice_main_send_attach_channels(&s->main_ch, dl);

    rs_spice_diag_t disp_diag = { 0 };
    rs_spice_connect_options_t disp_opt = opt;
    disp_opt.connection_id = minit.session_id;
    disp_opt.channel_type = RS_SPICE_CH_DISPLAY;
    disp_opt.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION);
    disp_opt.diag = &disp_diag;
    err = rs_spice_channel_connect(s->alloc, &disp_opt, &s->disp_ch, &lerr);
    if (!proven_is_ok(err)) {
        proven_mem_wipe((proven_mem_mut_t){
            .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
        });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        char dmsg[384];
        rs_spice_format_diag(&disp_diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }
    InterlockedExchange(&s->disp_up, 1);
    rs_win_log_appendf_utf8("INFO", "[Display] Connected (channel_caps=0x%x)",
                            (unsigned)s->disp_ch.channel_caps);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        if (ca_pem.size > 0u) s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_diag_t cur_diag = { 0 };
    rs_spice_connect_options_t cur_opt = opt;
    cur_opt.connection_id = minit.session_id;
    cur_opt.channel_type = RS_SPICE_CH_CURSOR;
    cur_opt.channel_caps = 0u;
    cur_opt.diag = &cur_diag;
    s->has_cur = proven_is_ok(rs_spice_channel_connect(s->alloc, &cur_opt, &s->cur_ch, &lerr));
    if (s->has_cur) {
        InterlockedExchange(&s->cur_up, 1);
        rs_win_log_append_utf8("INFO", "[Cursor] Connected");
    } else {
        char wmsg[384];
        rs_spice_format_diag(&cur_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
        rs_win_log_append_utf8("WARN", wmsg);
    }

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t inp_diag = { 0 };
        rs_spice_connect_options_t inp_opt = opt;
        inp_opt.connection_id = minit.session_id;
        inp_opt.channel_type = RS_SPICE_CH_INPUTS;
        inp_opt.channel_caps = 0u;
        inp_opt.diag = &inp_diag;
        s->has_inp = proven_is_ok(rs_spice_channel_connect(s->alloc, &inp_opt, &s->inp_ch, &lerr));
        if (s->has_inp) {
            InterlockedExchange(&s->inp_up, 1);
            rs_win_log_append_utf8("INFO", "[Inputs] Connected");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&inp_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("WARN", wmsg);
        }
    }

    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    if (ca_pem.size > 0u) {
        s->alloc.free_fn(s->alloc.ctx, ca_pem.ptr);
        ca_pem = (proven_mem_t){ 0 };
    }

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->disp_th = CreateThread(nullptr, 0u, rs_disp_thread_fn, s, 0u, nullptr);
        if (s->disp_th == nullptr) {
            InterlockedExchange(&s->disp_up, 0);
            InterlockedExchange(&s->cur_up, 0);
            InterlockedExchange(&s->inp_up, 0);
            InterlockedExchange(&s->stop_req, 1);
            rs_sess_set_status(s, RS_SESS_ERROR, L"Failed to start display worker thread");
        } else {
            if (s->has_cur) {
                s->cur_th = CreateThread(nullptr, 0u, rs_cursor_thread_fn, s, 0u, nullptr);
                if (s->cur_th == nullptr) InterlockedExchange(&s->cur_up, 0);
            }
            if (s->has_inp) {
                s->inp_th = CreateThread(nullptr, 0u, rs_inp_thread_fn, s, 0u, nullptr);
                if (s->inp_th == nullptr) InterlockedExchange(&s->inp_up, 0);
            }
            rs_sess_set_status(s, RS_SESS_CONNECTED, L"Connected");
        }
    } else {
        InterlockedExchange(&s->disp_up, 0);
        InterlockedExchange(&s->cur_up, 0);
        InterlockedExchange(&s->inp_up, 0);
    }

    bool server_error = false;
    proven_err_t main_err = PROVEN_OK;
    const char *main_stage = "recv";
    uint16_t main_msg_type = 0u;
    uint32_t main_msg_size = 0u;
    rs_win_ch_ctx_t main_ctx = { .s = s };
    while (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        err = rs_main_service_agent_tx(s);
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "send";
            break;
        }

        EnterCriticalSection(&s->agent_lock);
        bool fast_poll = (s->tx_count > 0u ||
                          (s->up.active && !s->up.waiting_start_ack) ||
                          (s->dn_prompt_pending && s->dn_prompt_decided));
        LeaveCriticalSection(&s->agent_lock);

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_poll_msg(
            &s->main_ch, s->alloc, fast_poll ? 5u : 25u, 3000u, &hdr, &body);
        if (err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "recv";
            break;
        }
        err = rs_main_dispatch_one(&main_ctx, hdr.type, proven_mem_view_from_owned(body));
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            server_error = true;
            main_err = err;
            main_stage = "handle";
            main_msg_type = hdr.type;
            main_msg_size = hdr.size;
            break;
        }
    }

    if (server_error && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_win_log_appendf_utf8(
            "ERROR",
            "[Main] %s error on %s (msg=%u, size=%u): %s [%s]",
            main_stage,
            rs_spice_msg_name(RS_SPICE_CH_MAIN, main_msg_type),
            (unsigned)main_msg_type,
            (unsigned)main_msg_size,
            proven_err_message(main_err),
            proven_err_name(main_err));
    }

    InterlockedExchange(&s->stop_req, 1);
    InterlockedExchange(&s->main_up, 0);
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->disp_th != nullptr) { WaitForSingleObject(s->disp_th, INFINITE); CloseHandle(s->disp_th); s->disp_th = nullptr; }
    if (s->cur_th != nullptr) { WaitForSingleObject(s->cur_th, INFINITE); CloseHandle(s->cur_th); s->cur_th = nullptr; }
    if (s->inp_th != nullptr) { WaitForSingleObject(s->inp_th, INFINITE); CloseHandle(s->inp_th); s->inp_th = nullptr; }

    EnterCriticalSection(&s->state_lock);
    bool keep_err = (s->phase == RS_SESS_ERROR);
    LeaveCriticalSection(&s->state_lock);
    if (!keep_err) {
        if (!server_error) {
            rs_win_log_appendf_utf8("INFO", "Session closed (%s:%u)",
                                    s->profile.host, (unsigned)s->profile.port);
        }
        rs_sess_set_status(
            s, RS_SESS_DISCONNECTED, server_error ? L"Disconnected" : L"Closed");
    }
    return 0u;
}

proven_err_t rs_win_session_start(
    HWND notify_hwnd,
    const rs_profile_t *profile,
    proven_u8str_view_t password_utf8,
    bool allow_insecure_plaintext,
    const rs_global_settings_t *settings,
    rs_win_session_t **out_sess) {
    if (profile == nullptr || out_sess == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_sess = nullptr;
    if (password_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_password)) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_session_t), 16u);
    if (!proven_is_ok(mem.err)) return mem.err;

    rs_win_session_t *s = (rs_win_session_t *)mem.value.ptr;
    memset(s, 0, sizeof(*s));
    s->alloc = alloc;
    s->notify_hwnd = notify_hwnd;
    s->profile = *profile;
    s->allow_plaintext = allow_insecure_plaintext;
    if (password_utf8.size > 0u && password_utf8.ptr != nullptr) {
        memcpy(s->temp_password, password_utf8.ptr, password_utf8.size);
    }
    s->temp_password[password_utf8.size] = '\0';
    s->phase = RS_SESS_CONNECTING;
    wcsncpy(s->status_msg, L"Connecting...", 127u);
    s->start_tick_ms = GetTickCount64();
    s->up.hf = INVALID_HANDLE_VALUE;
    s->dn.hf = INVALID_HANDLE_VALUE;

    if (settings != nullptr) {
        s->settings = *settings;
        rs_settings_normalize(&s->settings);
    } else {
        rs_settings_defaults(&s->settings);
    }

    proven_result_mem_mut_t tx_mem = alloc.alloc_fn(
        alloc.ctx, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP, 16u);
    if (!proven_is_ok(tx_mem.err)) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        alloc.free_fn(alloc.ctx, s);
        return tx_mem.err;
    }
    memset(tx_mem.value.ptr, 0, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP);
    s->tx_q = (rs_agent_chunk_node_t *)tx_mem.value.ptr;

    InitializeCriticalSection(&s->state_lock);
    InitializeCriticalSection(&s->display_lock);
    InitializeCriticalSection(&s->cursor_lock);
    InitializeCriticalSection(&s->input_lock);
    InitializeCriticalSection(&s->agent_lock);
    s->input_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (s->input_event == nullptr) {
        DeleteCriticalSection(&s->agent_lock);
        DeleteCriticalSection(&s->input_lock);
        DeleteCriticalSection(&s->cursor_lock);
        DeleteCriticalSection(&s->display_lock);
        DeleteCriticalSection(&s->state_lock);
        alloc.free_fn(alloc.ctx, s->tx_q);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        alloc.free_fn(alloc.ctx, s);
        return PROVEN_ERR_NOMEM;
    }

    rs_display_init(&s->disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    rs_cursor_init(&s->cursor, alloc);
    rs_vdagent_rx_init(&s->agent_rx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);

    s->main_th = CreateThread(nullptr, 0u, rs_main_thread_fn, s, 0u, nullptr);
    if (s->main_th == nullptr) {
        rs_win_session_stop(s);
        return PROVEN_ERR_INVALID_STATE;
    }

    *out_sess = s;
    return PROVEN_OK;
}

void rs_win_session_stop(rs_win_session_t *s) {
    if (s == nullptr) return;
    InterlockedExchange(&s->stop_req, 1);
    EnterCriticalSection(&s->state_lock);
    s->notify_hwnd = nullptr;
    LeaveCriticalSection(&s->state_lock);
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->main_th != nullptr) {
        WaitForSingleObject(s->main_th, INFINITE);
        CloseHandle(s->main_th);
        s->main_th = nullptr;
    }

    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->cur_ch);
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);

    EnterCriticalSection(&s->agent_lock);
    rs_close_upload_locked(s, "Stopped");
    rs_close_download_locked(s, true, "Stopped");
    if (s->tx_q != nullptr) {
        for (size_t i = 0u; i < s->tx_count; ++i) {
            size_t idx = (s->tx_head + i) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[idx].bytes != nullptr) {
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[idx].bytes);
            }
        }
        s->alloc.free_fn(s->alloc.ctx, s->tx_q);
        s->tx_q = nullptr;
    }
    if (s->host_clip_utf8 != nullptr) {
        s->alloc.free_fn(s->alloc.ctx, s->host_clip_utf8);
        s->host_clip_utf8 = nullptr;
    }
    if (s->guest_clip_utf8 != nullptr) {
        s->alloc.free_fn(s->alloc.ctx, s->guest_clip_utf8);
        s->guest_clip_utf8 = nullptr;
    }
    rs_vdagent_rx_destroy(&s->agent_rx);
    LeaveCriticalSection(&s->agent_lock);

    rs_cursor_destroy(&s->cursor);
    rs_display_destroy(&s->disp);
    if (s->input_event != nullptr) CloseHandle(s->input_event);
    DeleteCriticalSection(&s->agent_lock);
    DeleteCriticalSection(&s->input_lock);
    DeleteCriticalSection(&s->cursor_lock);
    DeleteCriticalSection(&s->display_lock);
    DeleteCriticalSection(&s->state_lock);

    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    proven_allocator_t alloc = s->alloc;
    alloc.free_fn(alloc.ctx, s);
}

void rs_win_session_update_settings(rs_win_session_t *s, const rs_global_settings_t *settings) {
    if (s == nullptr || settings == nullptr) return;
    EnterCriticalSection(&s->agent_lock);
    bool xfer_changed = (s->settings.file_xfer_enabled != settings->file_xfer_enabled);
    bool force_changed = (s->settings.force_resolution != settings->force_resolution) ||
                         (s->settings.forced_width != settings->forced_width) ||
                         (s->settings.forced_height != settings->forced_height);
    s->settings = *settings;
    rs_settings_normalize(&s->settings);
    if (s->agent_connected && xfer_changed) {
        rs_agent_queue_caps_locked(s, false);
    }
    if (s->agent_connected && force_changed && s->settings.force_resolution) {
        s->last_forced_w = s->settings.forced_width;
        s->last_forced_h = s->settings.forced_height;
        s->forced_attempts = 1u;
        s->last_forced_ms = GetTickCount64();
        rs_agent_queue_mon_cfg_locked(s, s->settings.forced_width, s->settings.forced_height);
    }
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_send_monitors_config(rs_win_session_t *s, uint32_t width, uint32_t height) {
    if (s == nullptr || width < RS_FORCED_W_MIN || height < RS_FORCED_H_MIN) return;
    if (width > RS_FORCED_W_MAX) width = RS_FORCED_W_MAX;
    if (height > RS_FORCED_H_MAX) height = RS_FORCED_H_MAX;
    EnterCriticalSection(&s->agent_lock);
    s->pending_mon_w = width;
    s->pending_mon_h = height;
    s->pending_mon_cfg = true;
    LeaveCriticalSection(&s->agent_lock);
}

void rs_win_session_set_host_clipboard_utf8(rs_win_session_t *s, const char *utf8, size_t len) {
    if (s == nullptr || utf8 == nullptr || len > RS_WIN_CLIP_MAX_BYTES) return;
    EnterCriticalSection(&s->agent_lock);
    rs_clipboard_mode_t cm = s->settings.clipboard_mode;
    if (cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_HOST_TO_GUEST) {
        proven_result_mem_mut_t mem = s->alloc.alloc_fn(s->alloc.ctx, len + 1u, 1u);
        if (proven_is_ok(mem.err)) {
            if (len > 0u) memcpy(mem.value.ptr, utf8, len);
            mem.value.ptr[len] = '\0';
            if (s->host_clip_utf8 != nullptr) s->alloc.free_fn(s->alloc.ctx, s->host_clip_utf8);
            s->host_clip_utf8 = (char *)mem.value.ptr;
            s->host_clip_len = len;
            if (s->agent_connected) {
                s->host_clip_grab_pending = true;
            }
        }
    }
    LeaveCriticalSection(&s->agent_lock);
}

bool rs_win_session_take_guest_clipboard_utf8(rs_win_session_t *s, char **out_utf8, size_t *out_len) {
    if (s == nullptr || out_utf8 == nullptr || out_len == nullptr) return false;
    *out_utf8 = nullptr;
    *out_len = 0u;
    EnterCriticalSection(&s->agent_lock);
    if (s->guest_clip_utf8 != nullptr) {
        *out_utf8 = s->guest_clip_utf8;
        *out_len = s->guest_clip_len;
        s->guest_clip_utf8 = nullptr;
        s->guest_clip_len = 0u;
    }
    LeaveCriticalSection(&s->agent_lock);
    return *out_utf8 != nullptr;
}

void rs_win_session_free_buf(rs_win_session_t *s, void *ptr) {
    if (s == nullptr || ptr == nullptr) return;
    s->alloc.free_fn(s->alloc.ctx, ptr);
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

void rs_win_session_enqueue_input(rs_win_session_t *s, const rs_win_input_cmd_t *cmd) {
    if (s == nullptr || cmd == nullptr) return;
    EnterCriticalSection(&s->input_lock);
    if (cmd->kind == RS_INP_CMD_MOUSE_POS && s->inp_count > 0u) {
        size_t tail = (s->inp_head + s->inp_count - 1u) % RS_WIN_INP_Q_CAP;
        if (s->inp_q[tail].kind == RS_INP_CMD_MOUSE_POS) {
            s->inp_q[tail] = *cmd;
            LeaveCriticalSection(&s->input_lock);
            SetEvent(s->input_event);
            return;
        }
    }
    if (s->inp_count < RS_WIN_INP_Q_CAP) {
        size_t tail = (s->inp_head + s->inp_count) % RS_WIN_INP_Q_CAP;
        s->inp_q[tail] = *cmd;
        ++s->inp_count;
    } else if (cmd->kind == RS_INP_CMD_RELEASE_ALL) {
        s->inp_head = 0u;
        s->inp_count = 1u;
        s->inp_q[0] = *cmd;
    }
    LeaveCriticalSection(&s->input_lock);
    if (s->input_event != nullptr) SetEvent(s->input_event);
}

bool rs_win_session_paint_surface_ex(
    rs_win_session_t *s,
    HDC hdc,
    RECT src_rect,
    RECT dst_rect,
    bool crisp_nearest) {
    if (s == nullptr || hdc == nullptr) return false;
    InterlockedExchange(&s->frame_pending, 0);
    int dst_w = dst_rect.right - dst_rect.left;
    int dst_h = dst_rect.bottom - dst_rect.top;
    if (dst_w <= 0 || dst_h <= 0) return false;

    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (prim == nullptr || prim->pixels == nullptr || prim->width == 0u || prim->height == 0u) {
        LeaveCriticalSection(&s->display_lock);
        return false;
    }

    int sl = src_rect.left;
    int st = src_rect.top;
    int sr = src_rect.right;
    int sb = src_rect.bottom;
    if (sr <= sl || sb <= st) {
        sl = 0;
        st = 0;
        sr = (int)prim->width;
        sb = (int)prim->height;
    }
    if (sl < 0) sl = 0;
    if (st < 0) st = 0;
    if (sr > (int)prim->width) sr = (int)prim->width;
    if (sb > (int)prim->height) sb = (int)prim->height;
    int sw = sr - sl;
    int sh = sb - st;
    if (sw <= 0 || sh <= 0) {
        LeaveCriticalSection(&s->display_lock);
        return false;
    }

    /* Slice starting at row `st` of height `sh` so ySrc=0 is exact top-down without GDI ambiguity. */
    const uint8_t *slice_bits = prim->pixels + ((size_t)st * (size_t)prim->width * 4u);
    BITMAPINFO bmi = { 0 };
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)prim->width;
    bmi.bmiHeader.biHeight = -(LONG)sh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (crisp_nearest) {
        SetStretchBltMode(hdc, COLORONCOLOR);
    } else {
        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
    }
    StretchDIBits(
        hdc,
        dst_rect.left, dst_rect.top, dst_w, dst_h,
        sl, 0, sw, sh,
        slice_bits,
        &bmi,
        DIB_RGB_COLORS,
        SRCCOPY);
    LeaveCriticalSection(&s->display_lock);
    return true;
}

bool rs_win_session_paint_surface(rs_win_session_t *s, HDC hdc, RECT dst_rect) {
    RECT empty_src = { 0, 0, 0, 0 };
    return rs_win_session_paint_surface_ex(s, hdc, empty_src, dst_rect, false);
}

bool rs_win_session_get_surface_size(rs_win_session_t *s, uint32_t *out_w, uint32_t *out_h) {
    if (s == nullptr || out_w == nullptr || out_h == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    bool ok = (prim != nullptr && prim->width > 0u && prim->height > 0u);
    if (ok) {
        *out_w = prim->width;
        *out_h = prim->height;
    }
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

bool rs_win_session_has_frame(rs_win_session_t *s) {
    if (s == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    bool ok = (prim != nullptr && prim->pixels != nullptr &&
               prim->width > 0u && prim->height > 0u &&
               (s->disp.marked ||
                s->disp.stats.draw_copy > 0u ||
                s->disp.stats.draw_fill > 0u ||
                s->disp.stats.copy_bits > 0u ||
                s->disp.stats.stream_frames > 0u));
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

rs_win_session_phase_t rs_win_session_get_status(
    rs_win_session_t *s,
    wchar_t *out_msg,
    size_t msg_cap) {
    if (s == nullptr) return RS_SESS_DISCONNECTED;
    EnterCriticalSection(&s->state_lock);
    rs_win_session_phase_t ph = s->phase;
    if (out_msg != nullptr && msg_cap > 0u) {
        wcsncpy(out_msg, s->status_msg, msg_cap - 1u);
        out_msg[msg_cap - 1u] = L'\0';
    }
    LeaveCriticalSection(&s->state_lock);
    return ph;
}

void rs_win_session_get_info(rs_win_session_t *s, rs_win_session_info_t *out) {
    if (out == nullptr) return;
    memset(out, 0, sizeof(*out));
    if (s == nullptr) return;

    snprintf(out->host, sizeof(out->host), "%s", s->profile.host);
    out->port = s->profile.port;
    out->use_tls = s->profile.use_tls;
    out->abs_mouse = (InterlockedCompareExchange(&s->abs_mouse, 0, 0) != 0);
    out->uptime_ms = GetTickCount64() - s->start_tick_ms;

    EnterCriticalSection(&s->state_lock);
    out->phase = s->phase;
    out->session_id = s->session_id;
    LeaveCriticalSection(&s->state_lock);

    out->main_connected = (InterlockedCompareExchange(&s->main_up, 0, 0) != 0);
    out->disp_connected = (InterlockedCompareExchange(&s->disp_up, 0, 0) != 0);
    out->cur_connected  = (InterlockedCompareExchange(&s->cur_up, 0, 0) != 0);
    out->inp_connected  = (InterlockedCompareExchange(&s->inp_up, 0, 0) != 0);

    uint64_t rmsg = 0u, tmsg = 0u;
    if (out->main_connected) {
        rs_spice_channel_get_stats(&s->main_ch, &out->main_rx_bytes, &out->main_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->disp_connected) {
        rs_spice_channel_get_stats(&s->disp_ch, &out->disp_rx_bytes, &out->disp_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->cur_connected) {
        rs_spice_channel_get_stats(&s->cur_ch, &out->cur_rx_bytes, &out->cur_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->inp_connected) {
        rs_spice_channel_get_stats(&s->inp_ch, &out->inp_rx_bytes, &out->inp_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    out->total_rx_bytes = out->main_rx_bytes + out->disp_rx_bytes + out->cur_rx_bytes + out->inp_rx_bytes;
    out->total_tx_bytes = out->main_tx_bytes + out->disp_tx_bytes + out->cur_tx_bytes + out->inp_tx_bytes;

    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (prim != nullptr) {
        out->guest_w = prim->width;
        out->guest_h = prim->height;
    }
    uint32_t sc = 0u;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_SURFACES; ++i) {
        if (s->disp.surfaces[i].active) ++sc;
    }
    size_t ci = 0u;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
        if (s->disp.cache.entries[i].used) ++ci;
    }
    out->surface_count = sc;
    out->cache_items = ci;
    out->cache_bytes = s->disp.cache.total_bytes;
    out->cache_max_bytes = s->disp.cache.max_bytes;
    out->disp_stats = s->disp.stats;
    LeaveCriticalSection(&s->display_lock);

    EnterCriticalSection(&s->agent_lock);
    out->vdagent_connected = s->agent_connected;
    out->vdagent_peer_caps = s->agent_peer_caps;
    out->preferred_compression = (uint8_t)s->settings.preferred_compression;
    out->xfer = s->xfer_snap;
    LeaveCriticalSection(&s->agent_lock);
}

bool rs_win_session_sync_cursor(
    rs_win_session_t *s,
    uint64_t *inout_gen,
    HCURSOR *inout_cursor,
    bool *out_visible) {
    if (s == nullptr || inout_gen == nullptr || inout_cursor == nullptr || out_visible == nullptr) {
        return false;
    }
    InterlockedExchange(&s->cursor_pending, 0);

    EnterCriticalSection(&s->cursor_lock);
    *out_visible = s->cursor.visible;
    if (s->cursor.generation == *inout_gen) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    *inout_gen = s->cursor.generation;
    bool has_img = s->cursor.has_image && s->cursor.current.bgra != nullptr &&
                   s->cursor.current.width > 0u && s->cursor.current.height > 0u;
    if (!has_img) {
        LeaveCriticalSection(&s->cursor_lock);
        if (*inout_cursor != nullptr) {
            DestroyIcon(*inout_cursor);
            *inout_cursor = nullptr;
        }
        return true;
    }

    uint16_t w = s->cursor.current.width;
    uint16_t h = s->cursor.current.height;
    uint16_t hx = s->cursor.current.hot_x < w ? s->cursor.current.hot_x : (uint16_t)(w - 1u);
    uint16_t hy = s->cursor.current.hot_y < h ? s->cursor.current.hot_y : (uint16_t)(h - 1u);
    size_t px_bytes = s->cursor.current.bgra_size;
    proven_result_mem_mut_t cp = s->alloc.alloc_fn(s->alloc.ctx, px_bytes, 16u);
    if (!proven_is_ok(cp.err)) {
        LeaveCriticalSection(&s->cursor_lock);
        return false;
    }
    memcpy(cp.value.ptr, s->cursor.current.bgra, px_bytes);
    LeaveCriticalSection(&s->cursor_lock);

    BITMAPV5HEADER bi = { 0 };
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = (LONG)w;
    bi.bV5Height = -(LONG)h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00ff0000u;
    bi.bV5GreenMask = 0x0000ff00u;
    bi.bV5BlueMask = 0x000000ffu;
    bi.bV5AlphaMask = 0xff000000u;

    void *dib_bits = nullptr;
    HDC sdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(
        sdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &dib_bits, nullptr, 0u);
    ReleaseDC(nullptr, sdc);

    HBITMAP mask_bmp = nullptr;
    size_t mask_stride = (size_t)(((w + 15u) / 16u) * 2u);
    proven_result_mem_mut_t mask_mem = s->alloc.alloc_fn(s->alloc.ctx, mask_stride * h, 1u);
    if (proven_is_ok(mask_mem.err)) {
        memset(mask_mem.value.ptr, 0, mask_stride * h);
        mask_bmp = CreateBitmap((int)w, (int)h, 1u, 1u, mask_mem.value.ptr);
        s->alloc.free_fn(s->alloc.ctx, mask_mem.value.ptr);
    }

    if (color_bmp != nullptr && dib_bits != nullptr && mask_bmp != nullptr) {
        memcpy(dib_bits, cp.value.ptr, px_bytes);
        ICONINFO ii = {
            .fIcon = FALSE,
            .xHotspot = hx,
            .yHotspot = hy,
            .hbmMask = mask_bmp,
            .hbmColor = color_bmp,
        };
        HCURSOR new_cur = CreateIconIndirect(&ii);
        if (new_cur != nullptr) {
            if (*inout_cursor != nullptr) DestroyIcon(*inout_cursor);
            *inout_cursor = new_cur;
        }
    }

    if (mask_bmp != nullptr) DeleteObject(mask_bmp);
    if (color_bmp != nullptr) DeleteObject(color_bmp);
    s->alloc.free_fn(s->alloc.ctx, cp.value.ptr);
    return true;
}

bool rs_win_session_is_abs_mouse(rs_win_session_t *s) {
    if (s == nullptr) return true;
    return InterlockedCompareExchange(&s->abs_mouse, 0, 0) != 0;
}

bool rs_win_session_is_vdagent_connected(rs_win_session_t *s) {
    if (s == nullptr) return false;
    EnterCriticalSection(&s->agent_lock);
    bool conn = s->agent_connected;
    LeaveCriticalSection(&s->agent_lock);
    return conn;
}

#endif /* _WIN32 */
