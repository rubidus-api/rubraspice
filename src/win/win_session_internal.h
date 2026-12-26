/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SESSION_INTERNAL_H
#define RUBRASPICE_WIN_SESSION_INTERNAL_H

#ifdef _WIN32

#include "win_session.h"
#include "win_audio.h"
#include "win_codec.h"
#include "win_sasl.h"
#include "win_smartcard.h"
#include "win_usbdk.h"
#include "win_webdav.h"

#include "rs_audio.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_spice_conn.h"
#include "rs_dns.h"
#include "rs_tunnel.h"
#include "rs_usbredir.h"
#include "rs_vdagent.h"
#include "rs_video.h"
#include "rs_wg_link.h"
#include "rs_wg_seal.h"

enum {
    RS_WIN_INP_Q_CAP      = 256u,
    RS_WIN_CA_MAX_BYTES   = (1024u * 1024u),
    RS_WIN_AGENT_TX_CAP   = 3072u,
    RS_WIN_UPLOAD_Q_CAP   = 16u,
    RS_WIN_XFER_CHUNK     = 16384u,
    RS_WIN_CLIP_MAX_BYTES = (2u * 1024u * 1024u),
};

static constexpr uint64_t RS_WIN_DL_MAX_BYTES = (2ULL * 1024ULL * 1024ULL * 1024ULL);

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

typedef struct {
    rs_win_session_t   *parent;
    uint32_t            slot_index;
    uint8_t             channel_id;
    bool                connected;
    volatile LONG       up;
    volatile LONG       frame_pending;
    CRITICAL_SECTION    lock;
    rs_display_state_t  disp;
    rs_win_codec_ctx_t *codec;
    rs_spice_channel_t  ch;
    HANDLE              th;
} rs_win_extra_disp_t;

typedef struct {
    rs_win_session_t   *parent;
    uint32_t            slot_index;
    uint8_t             channel_id;
    bool                connected;
    volatile LONG       up;
    CRITICAL_SECTION    lock;
    rs_spice_channel_t  ch;
    HANDLE              th;
    bool                attached;
    rs_win_usb_dev_t    dev;
    bool                cmd_attach;
    bool                cmd_detach;
    rs_win_usb_dev_t    pending_dev;
} rs_win_usb_slot_t;

struct rs_win_session {
    proven_allocator_t     alloc;
    HWND                   notify_hwnd;
    rs_profile_t           profile;
    bool                   allow_plaintext;
    rs_spice_auth_mode_t   auth_mode;
    char                   temp_username[RS_SASL_MAX_USERNAME_LEN + 1u];
    char                   temp_password[RS_SASL_MAX_PASSWORD_LEN + 1u];
    char                   temp_tunnel_pw[RS_WG_PW_MAX + 1u];   /* wiped right after the unseal */
    volatile LONG          stop_req;
    volatile LONG          frame_pending;
    volatile LONG          cursor_pending;
    volatile LONG          mouse_mode;      /* 0 unknown, RS_SPICE_MOUSE_MODE_SERVER (1), CLIENT (2) */
    bool                   client_mouse_req_sent; /* main-thread only */
    uint64_t               start_tick_ms;

    CRITICAL_SECTION       state_lock;
    rs_win_session_phase_t phase;
    wchar_t                status_msg[384];
    uint32_t               session_id;

    rs_mm_clock_t          mm_clock;        /* set by the main thread, read by Display threads */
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
    uint32_t               agent_peer_caps[2];
    bool                   have_peer_caps;
    int32_t                peer_max_clipboard;
    rs_vdagent_rx_t        agent_rx;
    rs_agent_chunk_node_t *tx_q;
    size_t                 tx_head;
    size_t                 tx_count;

    bool                   pending_mon_cfg;
    uint32_t               pending_mon_w;
    uint32_t               pending_mon_h;
    size_t                 pending_mon_multi_count;
    rs_vdagent_mon_cfg_t   pending_mon_multi[RS_WIN_MAX_MONITORS];
    uint32_t               last_forced_w;
    uint32_t               last_forced_h;
    uint32_t               forced_attempts;
    uint64_t               last_forced_ms;

    char                  *host_clip_utf8;
    size_t                 host_clip_len;
    bool                   host_clip_grab_pending;
    bool                   host_clip_release_pending;
    bool                   guest_clip_req_pending;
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

    rs_wg_link_t          *wg_link;     /* WireGuard profile: freed in rs_win_session_stop after the channels */
    rs_tunnel_t           *tunnel;
    uint32_t               wg_addr;     /* tunnel address, host order */
    uint32_t               host_ip;     /* the profile's host inside the tunnel, host order */
    rs_spice_channel_t     main_ch;
    rs_spice_channel_t     disp_ch;
    rs_win_extra_disp_t    extra_disp[RS_WIN_MAX_MONITORS - 1u];
    uint32_t               extra_disp_count;
    uint32_t               display_channels_hint;
    rs_spice_channel_t     cur_ch;
    rs_spice_channel_t     inp_ch;
    rs_spice_channel_t     pb_ch;
    rs_spice_channel_t     rec_ch;
    rs_spice_channel_t     webdav_ch;
    rs_spice_channel_t     scard_ch;
    rs_win_usb_slot_t      usb_slots[RS_WIN_MAX_USB_SLOTS];
    volatile LONG          usb_slot_count;
    volatile LONG          main_up;
    volatile LONG          disp_up;
    volatile LONG          cur_up;
    volatile LONG          inp_up;
    volatile LONG          pb_up;
    volatile LONG          srv_chan_known;  /* 1 once CHANNELS_LIST arrived */
    uint32_t               video_dec_mask;   /* MF decoders found at connect (RS_VIDEO_BIT) */
    volatile LONG          video_dropped;    /* codecs given up after decode failures */
    volatile LONG          video_stuck;      /* 1 once the viewer was told (WM_APP_VIDEO_STUCK) */
    volatile LONG          video_verdict;    /* rs_video_verdict_t from the first stream */
    volatile LONG          video_pref_first; /* codec put first in the last preference, 0 = none sent */
    volatile LONG          srv_chan_mask;   /* rs_spice_channel_type_mask() of it */
    volatile LONG          rec_up;
    volatile LONG          webdav_up;
    volatile LONG          scard_up;
    volatile LONG          webdav_reqs;
    volatile LONG          scard_readers;
    bool                   has_cur;
    bool                   has_inp;
    bool                   has_pb;
    bool                   has_rec;
    bool                   has_webdav;
    char                   wd_active_dir[RS_PROFILE_CA_CAP]; /* agent_lock; set at connect */
    bool                   wd_active_ro;                     /* agent_lock; set at connect */
    bool                   has_scard;
    bool                   pb_opus_cap;
    bool                   rec_opus_cap;

    CRITICAL_SECTION       audio_lock;
    rs_audio_playback_state_t pb_st;
    rs_audio_record_state_t   rec_st;

    HANDLE                 main_th;
    HANDLE                 disp_th;
    HANDLE                 cur_th;
    HANDLE                 inp_th;
    HANDLE                 pb_th;
    HANDLE                 rec_th;
    HANDLE                 webdav_th;
    HANDLE                 scard_th;
};

/* win_session.c */
/* false: not posted (stopping, no window, or the queue is full). */
bool rs_sess_post_ui(rs_win_session_t *s, UINT msg, WPARAM wp, LPARAM lp);
void rs_sess_set_status(rs_win_session_t *s, rs_win_session_phase_t phase, const wchar_t *msg);
void rs_sess_set_utf8_status(rs_win_session_t *s, rs_win_session_phase_t phase, const char *utf8_msg);

/* Waits up to poll_ms for one message of `ch` and gives it to `cb`. hdr->type is 0 when none came,
 * also on a receive error; after an error of `cb` it is the message's type. */
proven_err_t rs_sess_recv_one(
    rs_win_session_t *s, rs_spice_channel_t *ch, uint32_t poll_ms, uint32_t body_ms, uint32_t handle_ms,
    rs_spice_submsg_cb_t cb, void *cb_ctx, rs_spice_msg_hdr_t *hdr);
/* Logs why a channel ended, unless the session is stopping. `stage`: "send", or null for receive/handle. */
void rs_sess_log_channel_end(
    rs_win_session_t *s, const char *tag, uint8_t channel_type, const char *stage, const rs_spice_msg_hdr_t *hdr,
    proven_err_t err);

/* win_vdagent.c */
proven_err_t rs_agent_queue_msg_locked(
    rs_win_session_t *s,
    uint32_t msg_type,
    uint64_t opaque,
    proven_mem_view_t payload);
void rs_agent_clear_tx_locked(rs_win_session_t *s);
void rs_agent_queue_caps_locked(rs_win_session_t *s, bool request);
void rs_agent_queue_mon_cfg_locked(rs_win_session_t *s, uint32_t w, uint32_t h);
void rs_agent_queue_mon_cfg_multi_locked(
    rs_win_session_t *s,
    const rs_vdagent_mon_cfg_t *mons,
    size_t count);
void rs_agent_queue_xfer_status_locked(rs_win_session_t *s, uint32_t xid, uint32_t status);
proven_err_t rs_agent_on_msg_cb(void *vctx, uint32_t type, uint64_t opaque, proven_mem_view_t payload);
proven_err_t rs_main_service_agent_tx(rs_win_session_t *s);

/* win_xfer.c */
void rs_take_download_close_locked(
    rs_win_session_t *s,
    bool delete_partial,
    const char *status_msg,
    HANDLE *out_hf,
    wchar_t out_del_path[1024],
    bool *out_notify);
void rs_take_upload_close_locked(
    rs_win_session_t *s,
    const char *status_msg,
    HANDLE *out_hf,
    bool *out_notify);
void rs_close_download_locked(rs_win_session_t *s, bool delete_partial, const char *status_msg);
void rs_close_upload_locked(rs_win_session_t *s, const char *status_msg);
void rs_xfer_handle_agent_msg(rs_win_session_t *s, uint32_t type, proven_mem_view_t payload);
void rs_xfer_service_tx(rs_win_session_t *s);

/* win_sess_display.c */
DWORD WINAPI rs_disp_thread_fn(LPVOID param);
DWORD WINAPI rs_extra_disp_thread_fn(LPVOID param);

/* win_sess_audio.c */
DWORD WINAPI rs_pb_thread_fn(LPVOID param);
DWORD WINAPI rs_rec_thread_fn(LPVOID param);

/* win_sess_usb.c */
DWORD WINAPI rs_usb_slot_thread_fn(LPVOID param);

/* win_sess_aux.c */
DWORD WINAPI rs_cursor_thread_fn(LPVOID param);
DWORD WINAPI rs_inp_thread_fn(LPVOID param);
DWORD WINAPI rs_webdav_thread_fn(LPVOID param);
DWORD WINAPI rs_scard_thread_fn(LPVOID param);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SESSION_INTERNAL_H */
