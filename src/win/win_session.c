/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include <winsock2.h>
#include <mstcpip.h>

#include "win_session_internal.h"
#include "win_log.h"

#include "proven/error.h"
#include "proven/time.h"
#include "rs_inputs.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

bool rs_sess_post_ui(rs_win_session_t *s, UINT msg, WPARAM wp, LPARAM lp) {
    if (s == nullptr || InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) return false;
    EnterCriticalSection(&s->state_lock);
    HWND hwnd = s->notify_hwnd;
    LeaveCriticalSection(&s->state_lock);
    if (hwnd != nullptr && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        return PostMessageW(hwnd, msg, wp, lp) != FALSE;
    }
    return false;
}

void rs_sess_set_status(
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
    if (hwnd != nullptr) {
        (void)PostMessageW(hwnd, WM_APP_SESSION_STATE, (WPARAM)phase, 0);
    }
}

void rs_sess_set_utf8_status(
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
    if (GetFileType(hf) != FILE_TYPE_DISK) {
        if (out_win_err != nullptr) *out_win_err = ERROR_INVALID_HANDLE;
        CloseHandle(hf);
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

    DWORD total_target = (DWORD)fsz.QuadPart;
    DWORD total_read = 0u;
    DWORD rd_err = 0u;
    bool ok = true;
    while (total_read < total_target) {
        DWORD got = 0u;
        if (!ReadFile(hf, mem.value.ptr + total_read, total_target - total_read, &got, nullptr)) {
            rd_err = GetLastError();
            ok = false;
            break;
        }
        if (got == 0u) {
            rd_err = ERROR_HANDLE_EOF;
            ok = false;
            break;
        }
        total_read += got;
    }
    CloseHandle(hf);
    if (!ok || total_read != total_target) {
        if (out_win_err != nullptr) *out_win_err = rd_err;
        alloc.free_fn(alloc.ctx, mem.value.ptr);
        return false;
    }
    *out_pem = (proven_mem_t){ .ptr = mem.value.ptr, .size = mem.value.size };
    return true;
}

typedef struct {
    uint8_t extra_disp_ids[RS_WIN_MAX_MONITORS - 1u];
    size_t  extra_id_count;
    uint8_t usb_ids[RS_WIN_MAX_USB_SLOTS];
    size_t  usb_id_count;
    bool    have_channels_list;
    uint32_t type_mask;
} rs_win_chan_discovery_t;

typedef struct {
    rs_win_session_t        *s;
    rs_win_chan_discovery_t *disc;
} rs_win_ch_ctx_t;

static void rs_main_record_channels_list(
    rs_win_chan_discovery_t *disc,
    proven_mem_view_t body) {
    if (disc == nullptr) return;
    rs_spice_channel_id_t clist[64];
    size_t clist_n = 0u;
    if (!proven_is_ok(rs_spice_parse_channels_list(body, clist, 64u, &clist_n))) {
        return;
    }
    disc->have_channels_list = true;
    disc->type_mask = rs_spice_channel_type_mask(clist, clist_n < 64u ? clist_n : 64u);
    for (size_t ci = 0u; ci < clist_n; ++ci) {
        if (clist[ci].type == RS_SPICE_CH_DISPLAY && clist[ci].id > 0u &&
            disc->extra_id_count < (RS_WIN_MAX_MONITORS - 1u)) {
            bool dup = false;
            for (size_t ei = 0u; ei < disc->extra_id_count; ++ei) {
                if (disc->extra_disp_ids[ei] == clist[ci].id) {
                    dup = true;
                    break;
                }
            }
            if (!dup) disc->extra_disp_ids[disc->extra_id_count++] = clist[ci].id;
        } else if (clist[ci].type == RS_SPICE_CH_USBREDIR &&
                   disc->usb_id_count < RS_WIN_MAX_USB_SLOTS) {
            bool dup = false;
            for (size_t ui = 0u; ui < disc->usb_id_count; ++ui) {
                if (disc->usb_ids[ui] == clist[ci].id) {
                    dup = true;
                    break;
                }
            }
            if (!dup) disc->usb_ids[disc->usb_id_count++] = clist[ci].id;
        }
    }
}

/* Connects a channel and turns on TCP keepalive (first probe after 60 s of silence, then every 10 s),
 * so a router does not forget an idle connection and a dead one is noticed. A channel through the
 * tunnel has no socket of its own; the tunnel keeps itself alive. */
static proven_err_t rs_sess_connect(
    proven_allocator_t alloc,
    const rs_spice_connect_options_t *opt,
    rs_spice_channel_t *ch,
    rs_spice_link_err_t *lerr) {
    proven_err_t err = rs_spice_channel_connect(alloc, opt, ch, lerr);
    if (!proven_is_ok(err)) return err;
    proven_net_handle_t h = proven_net_conn_handle(&ch->tcp);
    if (h.valid) {
        struct tcp_keepalive ka = { .onoff = 1u, .keepalivetime = 60000u, .keepaliveinterval = 10000u };
        DWORD got = 0u;
        (void)WSAIoctl((SOCKET)h.raw, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), nullptr, 0u, &got, nullptr, nullptr);
    }
    return PROVEN_OK;
}

static void rs_sess_apply_mouse_mode(
    rs_win_session_t *s,
    uint32_t supported_modes,
    uint32_t cur_mode,
    proven_net_deadline_t dl,
    bool log_change) {
    LONG next = (cur_mode == RS_SPICE_MOUSE_MODE_CLIENT || cur_mode == RS_SPICE_MOUSE_MODE_SERVER)
        ? (LONG)cur_mode : 0L;
    LONG prev = InterlockedExchange(&s->mouse_mode, next);
    if (prev != next) {
        if (log_change && next != 0L) {
            rs_win_log_appendf_utf8(
                "INFO",
                "[Main] Mouse mode: %s",
                (next == (LONG)RS_SPICE_MOUSE_MODE_CLIENT) ? "Client (absolute)" : "Server (relative)");
        }
        rs_sess_post_ui(s, WM_APP_MOUSE_MODE, (WPARAM)next, 0);
    }
    if (rs_inputs_should_request_client_mouse(supported_modes, cur_mode, &s->client_mouse_req_sent)) {
        uint8_t mm_req[2];
        rs_inputs_encode_mouse_mode_request(RS_SPICE_MOUSE_MODE_CLIENT, mm_req);
        proven_err_t mm_err = rs_spice_channel_write_msg(
            &s->main_ch, RS_SPICE_MSGC_MAIN_MOUSE_MODE_REQUEST,
            (proven_mem_view_t){ .ptr = mm_req, .size = sizeof(mm_req) }, dl);
        if (!proven_is_ok(mm_err)) {
            s->client_mouse_req_sent = false;
            rs_win_log_appendf_utf8("WARN", "[Main] MOUSE_MODE_REQUEST failed: %s [%s]",
                                    proven_err_message(mm_err), proven_err_name(mm_err));
        }
    }
}

static uint64_t rs_sess_mono_ms(void) { return (uint64_t)proven_time_monotonic_now() / 1000000u; }

static proven_err_t rs_main_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_win_ch_ctx_t *ctx = (rs_win_ch_ctx_t *)vctx;
    rs_win_session_t *s = ctx->s;

    switch (sub_type) {
    case RS_SPICE_MSG_MAIN_CHANNELS_LIST:
        rs_main_record_channels_list(ctx->disc, sub_body);
        break;

    case RS_SPICE_MSG_MAIN_MOUSE_MODE: {
        uint32_t sup_modes = 0u, cur_mode = 0u;
        if (proven_is_ok(rs_inputs_parse_mouse_mode(sub_body, &sup_modes, &cur_mode))) {
            rs_sess_apply_mouse_mode(s, sup_modes, cur_mode, proven_net_deadline_in(2000u), true);
        } else {
            rs_win_log_appendf_utf8("WARN", "[Main] MOUSE_MODE message too short (%u bytes)", (unsigned)sub_body.size);
        }
        break;
    }

    case RS_SPICE_MSG_MAIN_MULTI_MEDIA_TIME:
        if (sub_body.size >= 4u) rs_mm_clock_set(&s->mm_clock, rs_get_u32_le(sub_body.ptr), rs_sess_mono_ms());
        break;

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED: {
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        bool n_up = false, n_dn = false;
        EnterCriticalSection(&s->agent_lock);
        rs_take_upload_close_locked(s, "Agent reconnected", &up_hf, &n_up);
        rs_take_download_close_locked(s, true, "Agent reconnected", &dn_hf, dn_del, &n_dn);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        s->agent_peer_caps[0] = 0u;
        s->agent_peer_caps[1] = 0u;
        s->agent_server_tokens = UINT32_MAX;
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        if (n_up || n_dn) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        rs_win_log_append_utf8("INFO", "[vdagent] Connected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;
    }

    case RS_SPICE_MSG_MAIN_AGENT_CONNECTED_TOKENS: {
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        bool n_up = false, n_dn = false;
        uint32_t toks = (sub_body.size >= 4u) ? rs_get_u32_le(sub_body.ptr) : 0u;
        EnterCriticalSection(&s->agent_lock);
        rs_take_upload_close_locked(s, "Agent reconnected", &up_hf, &n_up);
        rs_take_download_close_locked(s, true, "Agent reconnected", &dn_hf, dn_del, &n_dn);
        rs_agent_clear_tx_locked(s);
        s->agent_connected = true;
        s->agent_started = false;
        s->have_peer_caps = false;
        s->agent_peer_caps[0] = 0u;
        s->agent_peer_caps[1] = 0u;
        s->agent_server_tokens = toks;
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        if (n_up || n_dn) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        rs_win_log_appendf_utf8("INFO", "[vdagent] Connected (tokens=%u)", (unsigned)toks);
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;
    }

    case RS_SPICE_MSG_MAIN_AGENT_DISCONNECTED: {
        HANDLE up_hf = INVALID_HANDLE_VALUE;
        HANDLE dn_hf = INVALID_HANDLE_VALUE;
        wchar_t dn_del[1024] = { 0 };
        bool n_up = false, n_dn = false;
        EnterCriticalSection(&s->agent_lock);
        s->agent_connected = false;
        s->agent_started = false;
        s->have_peer_caps = false;
        s->agent_peer_caps[0] = 0u;
        s->agent_peer_caps[1] = 0u;
        s->agent_server_tokens = 0u;
        rs_agent_clear_tx_locked(s);
        rs_take_upload_close_locked(s, "Agent disconnected", &up_hf, &n_up);
        rs_take_download_close_locked(s, true, "Agent disconnected", &dn_hf, dn_del, &n_dn);
        rs_vdagent_rx_reset(&s->agent_rx);
        LeaveCriticalSection(&s->agent_lock);
        if (n_up || n_dn) rs_sess_post_ui(s, WM_APP_XFER_UPDATE, 0, 0);
        if (up_hf != INVALID_HANDLE_VALUE) CloseHandle(up_hf);
        if (dn_hf != INVALID_HANDLE_VALUE) CloseHandle(dn_hf);
        if (dn_del[0] != L'\0') DeleteFileW(dn_del);
        rs_win_log_append_utf8("INFO", "[vdagent] Disconnected");
        rs_sess_post_ui(s, WM_APP_SESSION_STATE, (WPARAM)RS_SESS_CONNECTED, 0);
        break;
    }

    case RS_SPICE_MSG_MAIN_AGENT_TOKEN:
        if (sub_body.size >= 4u) {
            uint32_t tok = rs_get_u32_le(sub_body.ptr);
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
        proven_err_t aerr = rs_vdagent_rx_feed(&s->agent_rx, sub_body, rs_agent_on_msg_cb, s);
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

typedef struct {
    rs_win_session_t        *s;
    rs_win_chan_discovery_t *disc;
    rs_spice_main_init_t    *minit;
    bool                    *got_init;
    uint16_t                *last_type;
    uint32_t                *last_size;
} rs_main_init_wait_ctx_t;

static proven_err_t rs_main_init_sub_cb(void *vctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    rs_main_init_wait_ctx_t *wctx = (rs_main_init_wait_ctx_t *)vctx;
    *wctx->last_type = sub_type;
    *wctx->last_size = (uint32_t)sub_body.size;
    if (sub_type == RS_SPICE_MSG_MAIN_INIT) {
        proven_err_t err = rs_spice_parse_main_init(sub_body, wctx->minit);
        if (proven_is_ok(err)) {
            *wctx->got_init = true;
            rs_mm_clock_set(&wctx->s->mm_clock, wctx->minit->multi_media_time, rs_sess_mono_ms());
        }
        return err;
    }
    rs_win_ch_ctx_t mctx = { .s = wctx->s, .disc = wctx->disc };
    return rs_main_sub_cb(&mctx, sub_type, sub_body);
}

static void rs_main_cleanup_creds(rs_win_session_t *s, proven_mem_t *ca_pem) {
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_tunnel_pw, .size = sizeof(s->temp_tunnel_pw)
    });
    if (ca_pem != nullptr && ca_pem->size > 0u) {
        s->alloc.free_fn(s->alloc.ctx, ca_pem->ptr);
        *ca_pem = (proven_mem_t){ 0 };
    }
}

static void rs_sess_clear_all_worker_up(rs_win_session_t *s) {
    if (s == nullptr) return;
    InterlockedExchange(&s->disp_up, 0);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        InterlockedExchange(&s->extra_disp[ek].up, 0);
    }
    InterlockedExchange(&s->cur_up, 0);
    InterlockedExchange(&s->inp_up, 0);
    InterlockedExchange(&s->pb_up, 0);
    InterlockedExchange(&s->rec_up, 0);
    InterlockedExchange(&s->webdav_up, 0);
    InterlockedExchange(&s->scard_up, 0);
    InterlockedExchange(&s->srv_chan_known, 0);
    InterlockedExchange(&s->srv_chan_mask, 0);
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        InterlockedExchange(&s->usb_slots[uk].up, 0);
    }
}

static void rs_sess_shutdown_all_io(rs_win_session_t *s, bool include_main) {
    if (s == nullptr) return;
    if (include_main && InterlockedCompareExchange(&s->main_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->main_ch);
    }
    if (InterlockedCompareExchange(&s->disp_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->disp_ch);
    }
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (InterlockedCompareExchange(&s->extra_disp[ek].up, 0, 0) != 0) {
            rs_spice_channel_shutdown_io(&s->extra_disp[ek].ch);
        }
    }
    if (InterlockedCompareExchange(&s->cur_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->cur_ch);
    }
    if (InterlockedCompareExchange(&s->inp_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->inp_ch);
    }
    if (InterlockedCompareExchange(&s->pb_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->pb_ch);
    }
    if (InterlockedCompareExchange(&s->rec_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->rec_ch);
    }
    if (InterlockedCompareExchange(&s->webdav_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->webdav_ch);
    }
    if (InterlockedCompareExchange(&s->scard_up, 0, 0) != 0) {
        rs_spice_channel_shutdown_io(&s->scard_ch);
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (InterlockedCompareExchange(&s->usb_slots[uk].up, 0, 0) != 0) {
            rs_spice_channel_shutdown_io(&s->usb_slots[uk].ch);
        }
    }
}

static void rs_tunnel_log(void *ctx, const char *level, const char *msg) {
    (void)ctx;
    rs_win_log_append_utf8(level, msg);
}

static bool rs_tunnel_cancelled(void *ctx) {
    rs_win_session_t *s = (rs_win_session_t *)ctx;
    return InterlockedCompareExchange(&s->stop_req, 0, 0) != 0;
}

/* Starts the profile's WireGuard tunnel (R5.3, R5.4). The settings are opened with the tunnel
 * password typed at Connect (D14), which is wiped right after, also for a reconnect. On failure
 * the error is logged and shown and false comes back: the profile is then not connected at all,
 * never directly. Keys and the password are not logged. */
static bool rs_sess_start_tunnel(rs_win_session_t *s) {
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    const char *why = nullptr;
    uint32_t hip = 0u;
    proven_u8str_view_t host = proven_u8str_view_from_cstr(s->profile.host);
    rs_sess_set_status(s, RS_SESS_CONNECTING, L"Unlocking the tunnel settings...");
    proven_err_t ue = rs_wg_conf_unseal_pw(
        s->alloc, s->profile.wg_conf_sealed,
        (proven_mem_view_t){ .ptr = (const proven_byte_t *)s->temp_tunnel_pw, .size = strlen(s->temp_tunnel_pw) }, &c, &d);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_tunnel_pw, .size = sizeof(s->temp_tunnel_pw) });
    if (!proven_is_ok(ue)) {
        rs_wg_conf_wipe(&c);
        why = ue == PROVEN_ERR_UNTRUSTED ? "[Tunnel] Wrong tunnel password (or damaged settings)"
            : ue == PROVEN_ERR_INVALID_ARG ? "[Tunnel] No tunnel password was given"
            : ue == PROVEN_ERR_UNSUPPORTED ? "[Tunnel] These WireGuard settings were saved by a newer RubraSpice: update it"
            : ue == PROVEN_ERR_NOMEM ? "[Tunnel] Not enough memory to open the WireGuard settings"
            : "[Tunnel] The WireGuard settings cannot be read: import the .conf again";
    } else if (!proven_is_ok(rs_tunnel_parse_ipv4(host, &hip))) {
        hip = 0u;
        if (!rs_dns_name_ok(host)) why = "[Tunnel] Host must be an IPv4 address or a host name inside the tunnel";
        else if (c.dns_count == 0u) why = "[Tunnel] Host is a name, but the .conf has no DNS = server to ask: use the IPv4 address";
    } else if (!rs_wg_conf_allows(&c, hip)) {
        why = "[Tunnel] Host is outside the tunnel's AllowedIPs";
    }
    proven_net_addr_t ep[4];
    size_t n_ep = 0u, i_ep = 0u;
    if (why == nullptr) {
        if (proven_is_ok(proven_net_resolve(proven_u8str_view_from_cstr(c.endpoint_host), c.endpoint_port, ep, 4u, &n_ep))) {
            while (i_ep < n_ep && ep[i_ep].family != PROVEN_NET_FAMILY_IPV4) ++i_ep;
        }
        if (i_ep >= n_ep) why = "[Tunnel] The WireGuard endpoint has no IPv4 address (name not resolved?)";
    }
    if (why == nullptr) {
        rs_wg_link_options_t o = { .conf = &c, .endpoint = ep[i_ep], .log = rs_tunnel_log };
        if (!proven_is_ok(rs_wg_link_open(s->alloc, &o, &s->wg_link))) why = "[Tunnel] Could not open a UDP socket for WireGuard";
    }
    bool cancelled = false;
    if (why == nullptr) {
        uint32_t a = c.address.ip;
        s->wg_addr = a;
        rs_win_log_appendf_utf8("INFO", "[Tunnel] WireGuard handshake (tunnel address %u.%u.%u.%u, MTU %u)",
                                a >> 24, (a >> 16) & 255u, (a >> 8) & 255u, a & 255u, (unsigned)c.mtu);
        rs_sess_set_status(s, RS_SESS_CONNECTING, L"WireGuard handshake...");
        proven_err_t e = rs_wg_link_handshake(s->wg_link, proven_net_deadline_in(15000u), rs_tunnel_cancelled, s);
        if (e == PROVEN_ERR_CANCELLED) {
            cancelled = true;
        } else if (!proven_is_ok(e)) {
            why = "[Tunnel] No WireGuard handshake response within 15 s: check the endpoint, the keys, and that the peer has this client";
        } else if (!proven_is_ok(rs_tunnel_start(s->alloc, c.address.ip, c.mtu, rs_wg_link_as_tunnel(s->wg_link), &s->tunnel))) {
            why = "[Tunnel] Could not start the tunnel";
        }
    }
    if (why == nullptr && !cancelled && hip == 0u) {
        /* Asked inside the tunnel only: the PC's resolver would tell the name to the outside. */
        rs_sess_set_status(s, RS_SESS_CONNECTING, L"Looking up the host name in the tunnel...");
        uint32_t ips[8];
        size_t n = 0u, i = 0u;
        proven_err_t e = rs_tunnel_resolve(s->tunnel, c.dns, c.dns_count, 53u, host, rs_tunnel_cancelled, s, ips, 8u, &n);
        while (proven_is_ok(e) && i < n && !rs_wg_conf_allows(&c, ips[i])) ++i;
        if (e == PROVEN_ERR_CANCELLED) cancelled = true;
        else if (e == PROVEN_ERR_NOT_FOUND) why = "[Tunnel] The tunnel's DNS server does not know Host (or it has no IPv4 address)";
        else if (!proven_is_ok(e)) why = "[Tunnel] No answer from the tunnel's DNS servers (TCP port 53): use the IPv4 address as Host";
        else if (i == n) why = "[Tunnel] Host's address is outside the tunnel's AllowedIPs";
        else hip = ips[i];
    }
    s->host_ip = hip;
    rs_wg_conf_wipe(&c);
    if (why != nullptr) {
        rs_win_log_append_utf8("ERROR", why);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, why);
        return false;
    }
    if (!cancelled) rs_sess_set_status(s, RS_SESS_CONNECTING, L"Connecting through WireGuard...");
    return !cancelled;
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

    if (s->profile.wg_conf_sealed[0] != '\0' && !rs_sess_start_tunnel(s)) {
        rs_main_cleanup_creds(s, nullptr);              /* never connect a tunnelled profile directly */
        return 0u;
    }

    proven_mem_t ca_pem = { 0 };
    if (s->profile.use_tls && s->profile.ca_path[0] != '\0') {
        DWORD ca_werr = 0u;
        if (!rs_load_ca_file(s->alloc, s->profile.ca_path, &ca_pem, &ca_werr)) {
            rs_main_cleanup_creds(s, nullptr);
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
        .username = proven_u8str_view_from_cstr(s->temp_username),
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
        .auth_mode = s->auth_mode,
        .allow_insecure_sasl_plain = false,
        .sasl_provider = rs_win_sasl_provider(),
        .tunnel = s->tunnel,                            /* null: direct; set: every channel goes through it */
        .tunnel_ip = s->tunnel != nullptr ? s->host_ip : 0u,
    };

    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    proven_err_t err = rs_sess_connect(s->alloc, &opt, &s->main_ch, &lerr);
    if (!proven_is_ok(err)) {
        rs_main_cleanup_creds(s, &ca_pem);
        char dmsg[384];
        rs_spice_format_diag(&diag, s->profile.host, s->profile.port, dmsg, sizeof(dmsg));
        rs_win_log_append_utf8("ERROR", dmsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, dmsg);
        return 0u;
    }
    InterlockedExchange(&s->main_up, 1);

    rs_win_log_appendf_utf8(
        "INFO",
        "[Main] Connected to %s:%u (auth=%s ssf=%u, mini_header=%u, common_caps=0x%x)",
        s->profile.host,
        (unsigned)s->profile.port,
        (s->main_ch.auth_mech[0] != '\0') ? s->main_ch.auth_mech : "SPICE",
        (unsigned)s->main_ch.auth_ssf,
        s->main_ch.mini_header ? 1u : 0u,
        (unsigned)s->main_ch.common_caps);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        rs_main_cleanup_creds(s, &ca_pem);
        rs_sess_clear_all_worker_up(s);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_main_init_t minit = { 0 };
    rs_win_chan_discovery_t disc = { 0 };
    bool got_init = false;
    uint16_t init_last_type = 0u;
    uint32_t init_last_size = 0u;
    proven_err_t init_err = PROVEN_OK;
    proven_net_deadline_t dl = proven_net_deadline_in(5000u);
    rs_main_init_wait_ctx_t init_wait = {
        .s = s,
        .disc = &disc,
        .minit = &minit,
        .got_init = &got_init,
        .last_type = &init_last_type,
        .last_size = &init_last_size,
    };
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
        err = rs_spice_channel_dispatch_msg(
            &s->main_ch, &hdr, proven_mem_view_from_owned(body), dl,
            rs_main_init_sub_cb, &init_wait);
        if (body.size > 0u) s->alloc.free_fn(s->alloc.ctx, body.ptr);
        if (!proven_is_ok(err)) {
            init_err = err;
            break;
        }
        if (got_init) break;
    }

    if (!got_init || minit.session_id == 0u) {
        rs_main_cleanup_creds(s, &ca_pem);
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
    s->display_channels_hint = minit.display_channels_hint;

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

    dl = proven_net_deadline_in(5000u);
    rs_sess_apply_mouse_mode(s, minit.supported_mouse_modes, minit.current_mouse_mode, dl, false);
    proven_err_t att_err = rs_spice_main_send_attach_channels(&s->main_ch, dl);
    if (!proven_is_ok(att_err)) {
        rs_main_cleanup_creds(s, &ca_pem);
        char emsg[384];
        snprintf(emsg, sizeof(emsg), "[Main] Failed to send ATTACH_CHANNELS: %s [%s]",
                 proven_err_message(att_err), proven_err_name(att_err));
        emsg[sizeof(emsg) - 1u] = '\0';
        rs_win_log_append_utf8("ERROR", emsg);
        rs_sess_set_utf8_status(s, RS_SESS_ERROR, emsg);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_win_ch_ctx_t pre_ctx = { .s = s, .disc = &disc };
    uint64_t disc_start_ms = GetTickCount64();
    while (!disc.have_channels_list &&
           InterlockedCompareExchange(&s->stop_req, 0, 0) == 0 &&
           (GetTickCount64() - disc_start_ms) < 800u) {
        rs_spice_msg_hdr_t ch_hdr;
        proven_mem_t ch_body;
        proven_err_t ch_err = rs_spice_channel_poll_msg(
            &s->main_ch, s->alloc, 50u, 3000u, &ch_hdr, &ch_body);
        if (ch_err == PROVEN_ERR_AGAIN) continue;
        if (!proven_is_ok(ch_err)) break;
        ch_err = rs_spice_channel_dispatch_msg(
            &s->main_ch, &ch_hdr, proven_mem_view_from_owned(ch_body),
            proven_net_deadline_in(2000u), rs_main_sub_cb, &pre_ctx);
        if (ch_body.size > 0u) s->alloc.free_fn(s->alloc.ctx, ch_body.ptr);
        if (!proven_is_ok(ch_err)) break;
    }
    uint8_t *extra_disp_ids = disc.extra_disp_ids;
    size_t extra_id_count = disc.extra_id_count;
    uint8_t *usb_ids = disc.usb_ids;
    size_t usb_id_count = disc.usb_id_count;
    bool have_channels_list = disc.have_channels_list;
    uint32_t chan_mask = disc.type_mask;
    InterlockedExchange(&s->srv_chan_mask, (LONG)chan_mask);
    InterlockedExchange(&s->srv_chan_known, have_channels_list ? 1 : 0);
    for (size_t i = 0u; i + 1u < extra_id_count; ++i) {
        for (size_t j = i + 1u; j < extra_id_count; ++j) {
            if (extra_disp_ids[j] < extra_disp_ids[i]) {
                uint8_t tmp = extra_disp_ids[i];
                extra_disp_ids[i] = extra_disp_ids[j];
                extra_disp_ids[j] = tmp;
            }
        }
    }
    if (!have_channels_list && s->display_channels_hint > 1u) {
        uint32_t max_h = s->display_channels_hint;
        if (max_h > RS_WIN_MAX_MONITORS) max_h = RS_WIN_MAX_MONITORS;
        for (uint32_t id = 1u; id < max_h && extra_id_count < (RS_WIN_MAX_MONITORS - 1u); ++id) {
            extra_disp_ids[extra_id_count++] = (uint8_t)id;
        }
    }

    rs_spice_diag_t disp_diag = { 0 };
    rs_spice_connect_options_t disp_opt = opt;
    disp_opt.connection_id = minit.session_id;
    disp_opt.channel_type = RS_SPICE_CH_DISPLAY;
    /* Announce every stream codec this PC can decode (MULTI_CODEC); without
     * it a server assumes MJPEG only. Extra displays copy these options. */
    s->video_dec_mask = rs_win_codec_probe_video_decoders();
    InterlockedExchange(&s->video_dropped, 0);
    InterlockedExchange(&s->video_stuck, 0);
    InterlockedExchange(&s->video_verdict, RS_VIDEO_VERDICT_NONE);
    InterlockedExchange(&s->video_pref_first, 0);
    {
        char dec_txt[96];
        rs_video_mask_text(s->video_dec_mask | RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_MJPEG), dec_txt, sizeof(dec_txt));
        rs_win_log_appendf_utf8("INFO", "[Video] Client decoders: %s (MJPEG by WIC, the rest by Media Foundation)",
                                dec_txt);
    }
    disp_opt.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION) |
                            (1u << RS_SPICE_DISPLAY_CAP_MONITORS_CONFIG) |
                            (1u << RS_SPICE_DISPLAY_CAP_STREAM_REPORT) |
                            (1u << RS_SPICE_DISPLAY_CAP_LZ4_COMPRESSION) |
                            rs_video_display_caps(s->video_dec_mask);
    disp_opt.diag = &disp_diag;
    err = rs_sess_connect(s->alloc, &disp_opt, &s->disp_ch, &lerr);
    if (!proven_is_ok(err)) {
        rs_main_cleanup_creds(s, &ca_pem);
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
    {
        char srv_txt[160];
        rs_win_log_appendf_utf8("INFO", "[Video] Server: %s",
                                rs_video_server_caps_text(s->disp_ch.channel_caps, srv_txt, sizeof(srv_txt)));
    }

    uint32_t ex_n = 0u;
    for (size_t ei = 0u;
         ei < extra_id_count && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0;
         ++ei) {
        rs_spice_diag_t ex_diag = { 0 };
        rs_spice_connect_options_t ex_opt = disp_opt;
        ex_opt.channel_id = extra_disp_ids[ei];
        ex_opt.diag = &ex_diag;
        rs_spice_link_err_t ex_lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_win_extra_disp_t *ed = &s->extra_disp[ex_n];
        if (proven_is_ok(rs_sess_connect(s->alloc, &ex_opt, &ed->ch, &ex_lerr))) {
            ed->parent = s;
            ed->channel_id = extra_disp_ids[ei];
            ed->connected = true;
            InterlockedExchange(&ed->up, 1);
            rs_win_log_appendf_utf8("INFO", "[Display#%u] Connected", (unsigned)ed->channel_id);
            ++ex_n;
        } else if (ex_lerr != RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            char wmsg[384];
            rs_spice_format_diag(&ex_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("WARN", wmsg);
        }
    }
    EnterCriticalSection(&s->display_lock);
    s->extra_disp_count = ex_n;
    LeaveCriticalSection(&s->display_lock);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) != 0) {
        rs_main_cleanup_creds(s, &ca_pem);
        rs_sess_clear_all_worker_up(s);
        InterlockedExchange(&s->main_up, 0);
        return 0u;
    }

    rs_spice_diag_t cur_diag = { 0 };
    rs_spice_connect_options_t cur_opt = opt;
    cur_opt.connection_id = minit.session_id;
    cur_opt.channel_type = RS_SPICE_CH_CURSOR;
    cur_opt.channel_caps = 0u;
    cur_opt.diag = &cur_diag;
    s->has_cur = proven_is_ok(rs_sess_connect(s->alloc, &cur_opt, &s->cur_ch, &lerr));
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
        s->has_inp = proven_is_ok(rs_sess_connect(s->alloc, &inp_opt, &s->inp_ch, &lerr));
        if (s->has_inp) {
            InterlockedExchange(&s->inp_up, 1);
            rs_win_log_append_utf8("INFO", "[Inputs] Connected");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&inp_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("WARN", wmsg);
        }
    }

    bool pb_en = false, rec_en = false, wd_en = false, sc_en = false;
    bool wd_ro = true;
    char wd_dir[RS_PROFILE_CA_CAP] = { 0 };
    EnterCriticalSection(&s->agent_lock);
    pb_en = s->settings.audio_playback_enabled;
    rec_en = s->settings.audio_record_enabled;
    wd_en = s->settings.webdav_enabled;
    wd_ro = s->settings.webdav_readonly;
    snprintf(wd_dir, sizeof(wd_dir), "%s", s->settings.webdav_share_dir);
    sc_en = s->settings.smartcard_enabled;
    LeaveCriticalSection(&s->agent_lock);

    if (pb_en && !rs_spice_channel_offered(have_channels_list, chan_mask, RS_SPICE_CH_PLAYBACK)) {
        rs_win_log_append_utf8("INFO", "[Playback] The VM has no SPICE sound device; add one on the host (M > Help: Guest Setup, 3 and 5)");
        pb_en = false;
    }
    if (rec_en && !rs_spice_channel_offered(have_channels_list, chan_mask, RS_SPICE_CH_RECORD)) {
        rs_win_log_append_utf8("INFO", "[Record] The VM has no SPICE sound input; add a duplex sound device on the host (M > Help: Guest Setup, 3 and 5)");
        rec_en = false;
    }
    if (wd_en && !rs_spice_channel_offered(have_channels_list, chan_mask, RS_SPICE_CH_WEBDAV)) {
        rs_win_log_append_utf8("INFO", "[WebDAV] The VM has no org.spice-space.webdav.0 port; add it on the host (M > Help: Guest Setup, 2 and 5)");
        wd_en = false;
    }
    if (pb_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->pb_opus_cap = rs_win_audio_probe_opus_decoder();
        rs_spice_diag_t pb_diag = { 0 };
        rs_spice_connect_options_t pb_opt = opt;
        pb_opt.connection_id = minit.session_id;
        pb_opt.channel_type = RS_SPICE_CH_PLAYBACK;
        pb_opt.channel_caps = (1u << RS_SPICE_PLAYBACK_CAP_VOLUME) |
                              (1u << RS_SPICE_PLAYBACK_CAP_LATENCY) |
                              (s->pb_opus_cap ? (1u << RS_SPICE_PLAYBACK_CAP_OPUS) : 0u);
        pb_opt.diag = &pb_diag;
        rs_spice_link_err_t pb_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_pb = proven_is_ok(rs_sess_connect(s->alloc, &pb_opt, &s->pb_ch, &pb_lerr));
        if (s->has_pb) {
            InterlockedExchange(&s->pb_up, 1);
            rs_win_log_appendf_utf8(
                "INFO", "[Playback] Connected (opus_cap=%s)", s->pb_opus_cap ? "on" : "off");
        } else if (pb_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Playback] The VM has no SPICE sound device; add one on the host (M > Help: Guest Setup, 3 and 5)");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&pb_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (rec_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->rec_opus_cap = rs_win_audio_probe_opus_encoder();
        rs_spice_diag_t rec_diag = { 0 };
        rs_spice_connect_options_t rec_opt = opt;
        rec_opt.connection_id = minit.session_id;
        rec_opt.channel_type = RS_SPICE_CH_RECORD;
        rec_opt.channel_caps = s->rec_opus_cap ? (1u << RS_SPICE_RECORD_CAP_OPUS) : 0u;
        rec_opt.diag = &rec_diag;
        rs_spice_link_err_t rec_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_rec = proven_is_ok(rs_sess_connect(s->alloc, &rec_opt, &s->rec_ch, &rec_lerr));
        if (s->has_rec) {
            bool srv_opus = ((s->rec_ch.channel_caps & (1u << RS_SPICE_RECORD_CAP_OPUS)) != 0u);
            InterlockedExchange(&s->rec_up, 1);
            rs_win_log_appendf_utf8(
                "INFO", "[Record] Connected (client_opus=%s, server_opus=%s)",
                s->rec_opus_cap ? "on" : "off",
                srv_opus ? "on" : "off");
        } else if (rec_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Record] The VM has no SPICE sound input; add a duplex sound device on the host (M > Help: Guest Setup, 3 and 5)");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&rec_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (wd_en && wd_dir[0] != '\0' && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t wd_diag = { 0 };
        rs_spice_connect_options_t wd_opt = opt;
        wd_opt.connection_id = minit.session_id;
        wd_opt.channel_type = RS_SPICE_CH_WEBDAV;
        wd_opt.channel_caps = 0u;
        wd_opt.diag = &wd_diag;
        rs_spice_link_err_t wd_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_webdav = proven_is_ok(rs_sess_connect(s->alloc, &wd_opt, &s->webdav_ch, &wd_lerr));
        if (s->has_webdav) {
            EnterCriticalSection(&s->agent_lock);
            snprintf(s->wd_active_dir, sizeof(s->wd_active_dir), "%s", wd_dir);
            s->wd_active_ro = wd_ro;
            LeaveCriticalSection(&s->agent_lock);
            InterlockedExchange(&s->webdav_up, 1);
            rs_win_log_appendf_utf8("INFO", "[WebDAV] Connected (ro=%s, dir=%s)",
                                    wd_ro ? "on" : "off", wd_dir);
        } else if (wd_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[WebDAV] The VM has no org.spice-space.webdav.0 port; add it on the host (M > Help: Guest Setup, 2 and 5)");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&wd_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    if (sc_en && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        rs_spice_diag_t sc_diag = { 0 };
        rs_spice_connect_options_t sc_opt = opt;
        sc_opt.connection_id = minit.session_id;
        sc_opt.channel_type = RS_SPICE_CH_SMARTCARD;
        sc_opt.channel_caps = 0u;
        sc_opt.diag = &sc_diag;
        rs_spice_link_err_t sc_lerr = RS_SPICE_LINK_ERR_ERROR;
        s->has_scard = proven_is_ok(rs_sess_connect(s->alloc, &sc_opt, &s->scard_ch, &sc_lerr));
        if (s->has_scard) {
            InterlockedExchange(&s->scard_up, 1);
            rs_win_log_append_utf8("INFO", "[Smartcard] Connected");
        } else if (sc_lerr == RS_SPICE_LINK_ERR_CHANNEL_NOT_AVAILABLE) {
            rs_win_log_append_utf8("INFO", "[Smartcard] Server has no smartcard channel");
        } else {
            char wmsg[384];
            rs_spice_format_diag(&sc_diag, s->profile.host, s->profile.port, wmsg, sizeof(wmsg));
            rs_win_log_append_utf8("INFO", wmsg);
        }
    }

    uint32_t usb_n = 0u;
    for (size_t ui = 0u;
         ui < usb_id_count && InterlockedCompareExchange(&s->stop_req, 0, 0) == 0;
         ++ui) {
        rs_spice_diag_t u_diag = { 0 };
        rs_spice_connect_options_t u_opt = opt;
        u_opt.connection_id = minit.session_id;
        u_opt.channel_type = RS_SPICE_CH_USBREDIR;
        u_opt.channel_id = usb_ids[ui];
        u_opt.channel_caps = 0u;
        u_opt.diag = &u_diag;
        rs_spice_link_err_t u_lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_win_usb_slot_t *us = &s->usb_slots[usb_n];
        if (proven_is_ok(rs_sess_connect(s->alloc, &u_opt, &us->ch, &u_lerr))) {
            us->parent = s;
            us->channel_id = usb_ids[ui];
            us->connected = true;
            InterlockedExchange(&us->up, 1);
            ++usb_n;
        }
    }
    InterlockedExchange(&s->usb_slot_count, (LONG)usb_n);
    if (usb_n > 0u) {
        rs_win_log_appendf_utf8("INFO", "[USBRedir] Connected %u channel(s)", (unsigned)usb_n);
    }

    rs_main_cleanup_creds(s, &ca_pem);

    if (InterlockedCompareExchange(&s->stop_req, 0, 0) == 0) {
        s->disp_th = CreateThread(nullptr, 0u, rs_disp_thread_fn, s, 0u, nullptr);
        if (s->disp_th == nullptr) {
            rs_sess_clear_all_worker_up(s);
            InterlockedExchange(&s->stop_req, 1);
            rs_sess_set_status(s, RS_SESS_ERROR, L"Failed to start display worker thread");
        } else {
            for (uint32_t ek = 0u; ek < s->extra_disp_count; ++ek) {
                if (s->extra_disp[ek].connected) {
                    s->extra_disp[ek].th = CreateThread(
                        nullptr, 0u, rs_extra_disp_thread_fn, &s->extra_disp[ek], 0u, nullptr);
                    if (s->extra_disp[ek].th == nullptr) {
                        InterlockedExchange(&s->extra_disp[ek].up, 0);
                    }
                }
            }
            if (s->has_cur) {
                s->cur_th = CreateThread(nullptr, 0u, rs_cursor_thread_fn, s, 0u, nullptr);
                if (s->cur_th == nullptr) InterlockedExchange(&s->cur_up, 0);
            }
            if (s->has_inp) {
                s->inp_th = CreateThread(nullptr, 0u, rs_inp_thread_fn, s, 0u, nullptr);
                if (s->inp_th == nullptr) InterlockedExchange(&s->inp_up, 0);
            }
            if (s->has_pb) {
                s->pb_th = CreateThread(nullptr, 0u, rs_pb_thread_fn, s, 0u, nullptr);
                if (s->pb_th == nullptr) InterlockedExchange(&s->pb_up, 0);
            }
            if (s->has_rec) {
                s->rec_th = CreateThread(nullptr, 0u, rs_rec_thread_fn, s, 0u, nullptr);
                if (s->rec_th == nullptr) InterlockedExchange(&s->rec_up, 0);
            }
            if (s->has_webdav) {
                s->webdav_th = CreateThread(nullptr, 0u, rs_webdav_thread_fn, s, 0u, nullptr);
                if (s->webdav_th == nullptr) InterlockedExchange(&s->webdav_up, 0);
            }
            if (s->has_scard) {
                s->scard_th = CreateThread(nullptr, 0u, rs_scard_thread_fn, s, 0u, nullptr);
                if (s->scard_th == nullptr) InterlockedExchange(&s->scard_up, 0);
            }
            uint32_t uslot_n = (uint32_t)InterlockedCompareExchange(&s->usb_slot_count, 0, 0);
            for (uint32_t uk = 0u; uk < uslot_n; ++uk) {
                if (s->usb_slots[uk].connected) {
                    s->usb_slots[uk].th = CreateThread(
                        nullptr, 0u, rs_usb_slot_thread_fn, &s->usb_slots[uk], 0u, nullptr);
                    if (s->usb_slots[uk].th == nullptr) {
                        InterlockedExchange(&s->usb_slots[uk].up, 0);
                    }
                }
            }
            rs_sess_set_status(s, RS_SESS_CONNECTED, L"Connected");
        }
    } else {
        rs_sess_clear_all_worker_up(s);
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
        err = rs_spice_channel_dispatch_msg(
            &s->main_ch, &hdr, proven_mem_view_from_owned(body),
            proven_net_deadline_in(2000u), rs_main_sub_cb, &main_ctx);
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
    rs_sess_shutdown_all_io(s, false);
    InterlockedExchange(&s->main_up, 0);
    if (s->input_event != nullptr) SetEvent(s->input_event);

    if (s->disp_th != nullptr) { WaitForSingleObject(s->disp_th, INFINITE); CloseHandle(s->disp_th); s->disp_th = nullptr; }
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (s->extra_disp[ek].th != nullptr) {
            WaitForSingleObject(s->extra_disp[ek].th, INFINITE);
            CloseHandle(s->extra_disp[ek].th);
            s->extra_disp[ek].th = nullptr;
        }
    }
    if (s->cur_th != nullptr) { WaitForSingleObject(s->cur_th, INFINITE); CloseHandle(s->cur_th); s->cur_th = nullptr; }
    if (s->inp_th != nullptr) { WaitForSingleObject(s->inp_th, INFINITE); CloseHandle(s->inp_th); s->inp_th = nullptr; }
    if (s->pb_th != nullptr) { WaitForSingleObject(s->pb_th, INFINITE); CloseHandle(s->pb_th); s->pb_th = nullptr; }
    if (s->rec_th != nullptr) { WaitForSingleObject(s->rec_th, INFINITE); CloseHandle(s->rec_th); s->rec_th = nullptr; }
    if (s->webdav_th != nullptr) { WaitForSingleObject(s->webdav_th, INFINITE); CloseHandle(s->webdav_th); s->webdav_th = nullptr; }
    if (s->scard_th != nullptr) { WaitForSingleObject(s->scard_th, INFINITE); CloseHandle(s->scard_th); s->scard_th = nullptr; }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (s->usb_slots[uk].th != nullptr) {
            WaitForSingleObject(s->usb_slots[uk].th, INFINITE);
            CloseHandle(s->usb_slots[uk].th);
            s->usb_slots[uk].th = nullptr;
        }
    }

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
    proven_u8str_view_t username_utf8,
    proven_u8str_view_t password_utf8,
    proven_u8str_view_t tunnel_pw_utf8,
    rs_spice_auth_mode_t auth_mode,
    bool allow_insecure_plaintext,
    const rs_global_settings_t *settings,
    rs_win_session_t **out_sess) {
    if (profile == nullptr || out_sess == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_sess = nullptr;
    if (username_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_username) ||
        password_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_password) ||
        tunnel_pw_utf8.size >= sizeof(((rs_win_session_t *)0)->temp_tunnel_pw)) {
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
    s->auth_mode = auth_mode;
    if (username_utf8.size > 0u && username_utf8.ptr != nullptr) {
        memcpy(s->temp_username, username_utf8.ptr, username_utf8.size);
    }
    s->temp_username[username_utf8.size] = '\0';
    if (password_utf8.size > 0u && password_utf8.ptr != nullptr) {
        memcpy(s->temp_password, password_utf8.ptr, password_utf8.size);
    }
    s->temp_password[password_utf8.size] = '\0';
    if (tunnel_pw_utf8.size > 0u && tunnel_pw_utf8.ptr != nullptr) {
        memcpy(s->temp_tunnel_pw, tunnel_pw_utf8.ptr, tunnel_pw_utf8.size);
    }
    s->temp_tunnel_pw[tunnel_pw_utf8.size] = '\0';
    s->phase = RS_SESS_CONNECTING;
    wcsncpy(s->status_msg, L"Connecting...", 127u);
    s->start_tick_ms = GetTickCount64();
    s->up.hf = INVALID_HANDLE_VALUE;
    s->dn.hf = INVALID_HANDLE_VALUE;
    s->peer_max_clipboard = -1;

    if (settings != nullptr) {
        s->settings = *settings;
        rs_settings_normalize(&s->settings);
    } else {
        rs_settings_defaults(&s->settings);
    }

    proven_result_mem_mut_t tx_mem = alloc.alloc_fn(
        alloc.ctx, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP, 16u);
    if (!proven_is_ok(tx_mem.err)) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_tunnel_pw, .size = sizeof(s->temp_tunnel_pw) });
        alloc.free_fn(alloc.ctx, s);
        return tx_mem.err;
    }
    memset(tx_mem.value.ptr, 0, sizeof(rs_agent_chunk_node_t) * RS_WIN_AGENT_TX_CAP);
    s->tx_q = (rs_agent_chunk_node_t *)tx_mem.value.ptr;

    InitializeCriticalSection(&s->state_lock);
    InitializeCriticalSection(&s->display_lock);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        s->extra_disp[ek].parent = s;
        s->extra_disp[ek].slot_index = ek;
        InitializeCriticalSection(&s->extra_disp[ek].lock);
        rs_display_init(&s->extra_disp[ek].disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        s->usb_slots[uk].parent = s;
        InitializeCriticalSection(&s->usb_slots[uk].lock);
    }
    InitializeCriticalSection(&s->cursor_lock);
    InitializeCriticalSection(&s->input_lock);
    InitializeCriticalSection(&s->agent_lock);
    InitializeCriticalSection(&s->audio_lock);
    s->input_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (s->input_event == nullptr) {
        for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
            DeleteCriticalSection(&s->usb_slots[uk].lock);
        }
        for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
            rs_display_destroy(&s->extra_disp[ek].disp);
            DeleteCriticalSection(&s->extra_disp[ek].lock);
        }
        DeleteCriticalSection(&s->audio_lock);
        DeleteCriticalSection(&s->agent_lock);
        DeleteCriticalSection(&s->input_lock);
        DeleteCriticalSection(&s->cursor_lock);
        DeleteCriticalSection(&s->display_lock);
        DeleteCriticalSection(&s->state_lock);
        alloc.free_fn(alloc.ctx, s->tx_q);
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password) });
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s->temp_tunnel_pw, .size = sizeof(s->temp_tunnel_pw) });
        alloc.free_fn(alloc.ctx, s);
        return PROVEN_ERR_NOMEM;
    }

    rs_display_init(&s->disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
    rs_cursor_init(&s->cursor, alloc);
    rs_vdagent_rx_init(&s->agent_rx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);
    rs_audio_playback_init(&s->pb_st);
    rs_audio_record_init(&s->rec_st);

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
    EnterCriticalSection(&s->state_lock);
    s->notify_hwnd = nullptr;
    LeaveCriticalSection(&s->state_lock);
    InterlockedExchange(&s->stop_req, 1);
    if (s->input_event != nullptr) SetEvent(s->input_event);
    rs_sess_shutdown_all_io(s, true);

    if (s->main_th != nullptr) {
        WaitForSingleObject(s->main_th, INFINITE);
        CloseHandle(s->main_th);
        s->main_th = nullptr;
    }

    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (s->usb_slots[uk].connected) {
            rs_spice_channel_close(&s->usb_slots[uk].ch);
        }
    }
    rs_spice_channel_close(&s->scard_ch);
    rs_spice_channel_close(&s->webdav_ch);
    rs_spice_channel_close(&s->rec_ch);
    rs_spice_channel_close(&s->pb_ch);
    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->cur_ch);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (s->extra_disp[ek].connected) {
            rs_spice_channel_close(&s->extra_disp[ek].ch);
        }
    }
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);
    /* after every channel is closed: the tunnel's last RSTs still need the link */
    if (s->tunnel != nullptr) {
        rs_tunnel_stop(s->tunnel);
        s->tunnel = nullptr;
    }
    if (s->wg_link != nullptr) {
        rs_wg_link_close(s->wg_link);
        s->wg_link = nullptr;
    }

    EnterCriticalSection(&s->agent_lock);
    rs_close_upload_locked(s, "Stopped");
    rs_close_download_locked(s, true, "Stopped");
    if (s->tx_q != nullptr) {
        for (size_t i = 0u; i < s->tx_count; ++i) {
            size_t idx = (s->tx_head + i) % RS_WIN_AGENT_TX_CAP;
            if (s->tx_q[idx].bytes != nullptr) {
                if (s->tx_q[idx].len > 0u) {
                    SecureZeroMemory(s->tx_q[idx].bytes, s->tx_q[idx].len);
                }
                s->alloc.free_fn(s->alloc.ctx, s->tx_q[idx].bytes);
            }
        }
        s->alloc.free_fn(s->alloc.ctx, s->tx_q);
        s->tx_q = nullptr;
    }
    if (s->host_clip_utf8 != nullptr) {
        if (s->host_clip_len > 0u) SecureZeroMemory(s->host_clip_utf8, s->host_clip_len);
        s->alloc.free_fn(s->alloc.ctx, s->host_clip_utf8);
        s->host_clip_utf8 = nullptr;
        s->host_clip_len = 0u;
    }
    if (s->guest_clip_utf8 != nullptr) {
        if (s->guest_clip_len > 0u) SecureZeroMemory(s->guest_clip_utf8, s->guest_clip_len);
        s->alloc.free_fn(s->alloc.ctx, s->guest_clip_utf8);
        s->guest_clip_utf8 = nullptr;
        s->guest_clip_len = 0u;
    }
    rs_vdagent_rx_destroy(&s->agent_rx);
    LeaveCriticalSection(&s->agent_lock);

    rs_cursor_destroy(&s->cursor);
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        rs_display_destroy(&s->extra_disp[ek].disp);
        DeleteCriticalSection(&s->extra_disp[ek].lock);
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        DeleteCriticalSection(&s->usb_slots[uk].lock);
    }
    rs_display_destroy(&s->disp);
    if (s->input_event != nullptr) CloseHandle(s->input_event);
    DeleteCriticalSection(&s->audio_lock);
    DeleteCriticalSection(&s->agent_lock);
    DeleteCriticalSection(&s->input_lock);
    DeleteCriticalSection(&s->cursor_lock);
    DeleteCriticalSection(&s->display_lock);
    DeleteCriticalSection(&s->state_lock);

    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_username, .size = sizeof(s->temp_username)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_password, .size = sizeof(s->temp_password)
    });
    proven_mem_wipe((proven_mem_mut_t){
        .ptr = (proven_byte_t *)s->temp_tunnel_pw, .size = sizeof(s->temp_tunnel_pw)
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

void rs_win_session_free_buf(rs_win_session_t *s, void *ptr) {
    if (s == nullptr || ptr == nullptr) return;
    s->alloc.free_fn(s->alloc.ctx, ptr);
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
    if (cmd->kind == RS_INP_CMD_MOUSE_MOTION && s->inp_count > 0u) {
        rs_win_input_cmd_t *last = &s->inp_q[(s->inp_head + s->inp_count - 1u) % RS_WIN_INP_Q_CAP];
        if (last->kind == RS_INP_CMD_MOUSE_MOTION &&
            rs_inputs_merge_motion(&last->dx, &last->dy, cmd->dx, cmd->dy)) {
            LeaveCriticalSection(&s->input_lock);
            if (s->input_event != nullptr) SetEvent(s->input_event);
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

bool rs_win_session_get_surface_size(rs_win_session_t *s, uint32_t *out_w, uint32_t *out_h) {
    if (s == nullptr || out_w == nullptr || out_h == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    bool ok = false;
    if (s->extra_disp_count == 0u && s->disp.head_count > 0u &&
        s->disp.heads[0].active && s->disp.heads[0].width > 0u && s->disp.heads[0].height > 0u) {
        *out_w = s->disp.heads[0].width;
        *out_h = s->disp.heads[0].height;
        ok = true;
    } else {
        const rs_surface_t *prim = rs_display_primary(&s->disp);
        ok = (prim != nullptr && prim->width > 0u && prim->height > 0u);
        if (ok) {
            *out_w = prim->width;
            *out_h = prim->height;
        }
    }
    LeaveCriticalSection(&s->display_lock);
    return ok;
}

void rs_win_session_ack_frame(rs_win_session_t *s, uint32_t channel_id) {
    if (s == nullptr) return;
    if (channel_id == 0u) {
        InterlockedExchange(&s->frame_pending, 0);
        return;
    }
    EnterCriticalSection(&s->display_lock);
    uint32_t ex = s->extra_disp_count;
    LeaveCriticalSection(&s->display_lock);
    if (ex > RS_WIN_MAX_MONITORS - 1u) ex = RS_WIN_MAX_MONITORS - 1u;
    for (uint32_t k = 0u; k < ex; ++k) {
        if (s->extra_disp[k].channel_id == (uint8_t)channel_id) {
            InterlockedExchange(&s->extra_disp[k].frame_pending, 0);
        }
    }
}

rs_head_state_t rs_win_session_head_state(rs_win_session_t *s, uint32_t mon_idx) {
    if (s == nullptr) return RS_HEAD_NO_SURFACE;
    EnterCriticalSection(&s->display_lock);
    rs_head_state_t st = RS_HEAD_SHOWN;          /* monitors on their own channels: drawn as they are */
    if (s->extra_disp_count == 0u) st = rs_display_head_state(&s->disp, mon_idx);
    LeaveCriticalSection(&s->display_lock);
    return st;
}

bool rs_win_session_primary_blank(rs_win_session_t *s) {
    if (s == nullptr) return false;
    EnterCriticalSection(&s->display_lock);
    bool blank = s->extra_disp_count == 0u && rs_display_primary_blank(&s->disp);
    LeaveCriticalSection(&s->display_lock);
    return blank;
}

uint32_t rs_win_session_primary_keeps(rs_win_session_t *s) {
    if (s == nullptr) return 0u;
    EnterCriticalSection(&s->display_lock);
    uint32_t n = s->disp.primary_keeps;
    LeaveCriticalSection(&s->display_lock);
    return n;
}

bool rs_win_session_redraw_size(rs_win_session_t *s, uint32_t *out_w, uint32_t *out_h) {
    if (s == nullptr || out_w == nullptr || out_h == nullptr) return false;
    uint32_t w = 0u, h = 0u;
    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (s->extra_disp_count == 0u && s->disp.head_count <= 1u && prim != nullptr) {
        w = prim->width;
        h = prim->height;
    }
    LeaveCriticalSection(&s->display_lock);
    if (w < RS_FORCED_W_MIN || h < RS_FORCED_H_MIN || w > RS_FORCED_W_MAX || h > RS_FORCED_H_MAX) return false;
    *out_w = w;
    *out_h = h;
    return true;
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
    out->abs_mouse = (rs_win_session_get_mouse_mode(s) == RS_SPICE_MOUSE_MODE_CLIENT);
    out->uptime_ms = GetTickCount64() - s->start_tick_ms;

    EnterCriticalSection(&s->state_lock);
    out->phase = s->phase;
    out->session_id = s->session_id;
    LeaveCriticalSection(&s->state_lock);

    out->main_connected = (InterlockedCompareExchange(&s->main_up, 0, 0) != 0);
    out->disp_connected = (InterlockedCompareExchange(&s->disp_up, 0, 0) != 0);
    out->cur_connected  = (InterlockedCompareExchange(&s->cur_up, 0, 0) != 0);
    out->inp_connected  = (InterlockedCompareExchange(&s->inp_up, 0, 0) != 0);
    out->pb_connected     = (InterlockedCompareExchange(&s->pb_up, 0, 0) != 0);
    out->rec_connected    = (InterlockedCompareExchange(&s->rec_up, 0, 0) != 0);
    out->webdav_connected = (InterlockedCompareExchange(&s->webdav_up, 0, 0) != 0);
    out->scard_connected  = (InterlockedCompareExchange(&s->scard_up, 0, 0) != 0);
    out->srv_chan_known   = (InterlockedCompareExchange(&s->srv_chan_known, 0, 0) != 0);
    out->srv_chan_mask    = (uint32_t)InterlockedCompareExchange(&s->srv_chan_mask, 0, 0);
    out->video_dec_mask   = s->video_dec_mask;
    out->video_dropped    = (uint32_t)InterlockedCompareExchange(&s->video_dropped, 0, 0);
    out->video_verdict    = (int)InterlockedCompareExchange(&s->video_verdict, 0, 0);
    out->video_pref_first = (uint8_t)InterlockedCompareExchange(&s->video_pref_first, 0, 0);
    out->webdav_reqs      = (uint32_t)InterlockedCompareExchange(&s->webdav_reqs, 0, 0);
    out->scard_readers    = (uint32_t)InterlockedCompareExchange(&s->scard_readers, 0, 0);
    out->usb_slot_count   = (uint32_t)InterlockedCompareExchange(&s->usb_slot_count, 0, 0);

    if (s->wg_link == nullptr) {
        snprintf(out->tunnel, sizeof(out->tunnel), "none (direct)");
    } else {
        rs_wg_link_stats_t ws;
        rs_wg_link_stats(s->wg_link, &ws);
        rs_utcp_stats_t ts = { 0 };
        if (s->tunnel != nullptr) rs_tunnel_stats(s->tunnel, &ts);
        uint64_t drops = 0u;
        for (int i = 0; i < RS_WG_DROP__COUNT; ++i) drops += ws.wg.drops[i];
        int64_t ago = ws.wg.last_handshake ? ((int64_t)proven_time_monotonic_now() - ws.wg.last_handshake) / RS_WG_SEC : -1;
        uint32_t a = s->wg_addr;
        snprintf(out->tunnel, sizeof(out->tunnel),
                 "WireGuard %u.%u.%u.%u %s, handshakes %llu (last %llds ago, RTT %ums), packets out %llu in %llu, "
                 "drops %llu (auth %llu, replay %llu, foreign %llu), TCP retransmits %llu",
                 a >> 24, (a >> 16) & 255u, (a >> 8) & 255u, a & 255u, ws.ready ? "up" : "down",
                 (unsigned long long)ws.wg.handshakes, (long long)ago, (unsigned)(ws.last_rtt_ns / 1000000),
                 (unsigned long long)ws.wg.tx_packets, (unsigned long long)ws.wg.rx_packets,
                 (unsigned long long)drops, (unsigned long long)ws.wg.drops[RS_WG_DROP_AUTH],
                 (unsigned long long)ws.wg.drops[RS_WG_DROP_REPLAY], (unsigned long long)ws.foreign,
                 (unsigned long long)(ts.retransmits + ts.fast_retransmits));
    }

    uint64_t rmsg = 0u, tmsg = 0u;
    if (out->main_connected) {
        memcpy(out->auth_mech, s->main_ch.auth_mech, sizeof(out->auth_mech));
        out->auth_mech[sizeof(out->auth_mech) - 1u] = '\0';
        out->auth_ssf = s->main_ch.auth_ssf;
        rs_spice_channel_get_stats(&s->main_ch, &out->main_rx_bytes, &out->main_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->disp_connected) {
        rs_spice_channel_get_stats(&s->disp_ch, &out->disp_rx_bytes, &out->disp_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    for (uint32_t ek = 0u; ek < RS_WIN_MAX_MONITORS - 1u; ++ek) {
        if (InterlockedCompareExchange(&s->extra_disp[ek].up, 0, 0) != 0) {
            uint64_t erx = 0u, etx = 0u, ermsg = 0u, etmsg = 0u;
            rs_spice_channel_get_stats(&s->extra_disp[ek].ch, &erx, &etx, &ermsg, &etmsg);
            out->disp_rx_bytes += erx;
            out->disp_tx_bytes += etx;
            out->total_rx_msgs += ermsg;
            out->total_tx_msgs += etmsg;
        }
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
    if (out->pb_connected) {
        rs_spice_channel_get_stats(&s->pb_ch, &out->pb_rx_bytes, &out->pb_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->rec_connected) {
        rs_spice_channel_get_stats(&s->rec_ch, &out->rec_rx_bytes, &out->rec_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->webdav_connected) {
        rs_spice_channel_get_stats(&s->webdav_ch, &out->webdav_rx_bytes, &out->webdav_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    if (out->scard_connected) {
        rs_spice_channel_get_stats(&s->scard_ch, &out->scard_rx_bytes, &out->scard_tx_bytes, &rmsg, &tmsg);
        out->total_rx_msgs += rmsg;
        out->total_tx_msgs += tmsg;
    }
    for (uint32_t uk = 0u; uk < RS_WIN_MAX_USB_SLOTS; ++uk) {
        if (InterlockedCompareExchange(&s->usb_slots[uk].up, 0, 0) != 0) {
            uint64_t urx = 0u, utx = 0u, urmsg = 0u, utmsg = 0u;
            rs_spice_channel_get_stats(&s->usb_slots[uk].ch, &urx, &utx, &urmsg, &utmsg);
            out->usb_rx_bytes += urx;
            out->usb_tx_bytes += utx;
            out->total_rx_msgs += urmsg;
            out->total_tx_msgs += utmsg;
        }
        EnterCriticalSection(&s->usb_slots[uk].lock);
        if (s->usb_slots[uk].attached) ++out->usb_attached_count;
        LeaveCriticalSection(&s->usb_slots[uk].lock);
    }
    out->total_rx_bytes = out->main_rx_bytes + out->disp_rx_bytes + out->cur_rx_bytes +
                          out->inp_rx_bytes + out->pb_rx_bytes + out->rec_rx_bytes +
                          out->webdav_rx_bytes + out->scard_rx_bytes + out->usb_rx_bytes;
    out->total_tx_bytes = out->main_tx_bytes + out->disp_tx_bytes + out->cur_tx_bytes +
                          out->inp_tx_bytes + out->pb_tx_bytes + out->rec_tx_bytes +
                          out->webdav_tx_bytes + out->scard_tx_bytes + out->usb_tx_bytes;

    EnterCriticalSection(&s->audio_lock);
    out->pb_active = s->pb_st.started;
    out->pb_mode = s->pb_st.mode;
    out->pb_freq = s->pb_st.frequency;
    out->pb_channels = s->pb_st.channels;
    out->pb_muted = s->pb_st.muted;
    out->rec_active = s->rec_st.started;
    out->rec_mode = s->rec_st.mode;
    out->rec_freq = s->rec_st.frequency;
    out->rec_channels = s->rec_st.channels;
    out->rec_muted = s->rec_st.muted;
    LeaveCriticalSection(&s->audio_lock);

    EnterCriticalSection(&s->display_lock);
    const rs_surface_t *prim = rs_display_primary(&s->disp);
    if (prim != nullptr) {
        out->guest_w = prim->width;
        out->guest_h = prim->height;
    }
    uint32_t sc = 0u;
    if (s->disp.surfaces != nullptr) {
        for (size_t i = 0u; i < s->disp.surface_cap; ++i) {
            if (s->disp.surfaces[i].active) ++sc;
        }
    }
    size_t ci = 0u;
    if (s->disp.cache.entries != nullptr) {
        for (size_t i = 0u; i < s->disp.cache.entry_cap; ++i) {
            if (s->disp.cache.entries[i].used) ++ci;
        }
    }
    out->surface_count = sc;
    out->cache_items = ci;
    out->cache_bytes = s->disp.cache.total_bytes;
    out->cache_max_bytes = s->disp.cache.max_bytes;
    out->disp_stats = s->disp.stats;
    LeaveCriticalSection(&s->display_lock);

    out->monitor_count = rs_win_session_get_monitor_count(s, &out->max_monitors);

    EnterCriticalSection(&s->agent_lock);
    out->vdagent_connected = s->agent_connected;
    out->vdagent_peer_caps = s->agent_peer_caps[0];
    out->preferred_compression = (uint8_t)s->settings.preferred_compression;
    out->xfer = s->xfer_snap;
    LeaveCriticalSection(&s->agent_lock);
}

uint32_t rs_win_session_get_mouse_mode(rs_win_session_t *s) {
    if (s == nullptr) return 0u;
    return (uint32_t)InterlockedCompareExchange(&s->mouse_mode, 0, 0);
}

bool rs_win_session_is_abs_mouse(rs_win_session_t *s) {
    if (s == nullptr) return true;
    return rs_win_session_get_mouse_mode(s) == RS_SPICE_MOUSE_MODE_CLIENT;
}

#endif /* _WIN32 */
