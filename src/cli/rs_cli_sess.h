/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_SESS_H
#define RUBRASPICE_CLI_SESS_H

/* The windowless SPICE session of rubraspice-cli (plan script-runner, R6.1): main, display and
 * inputs channels on one thread, pumped by the caller. No listener, no thread, no window. */

#include "proven.h"
#include "rs_audio.h"
#include "rs_display.h"
#include "rs_inputs.h"
#include "rs_opus.h"
#include "rs_spice_conn.h"
#include "rs_vdagent.h"
#include "rs_ws.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    proven_u8str_view_t ws_url;      /* not empty: SPICE over this WebSocket; host, port and use_tls are unused */
    proven_u8str_view_t host;
    uint16_t            port;
    bool                use_tls;
    proven_mem_view_t   ca_pem;      /* empty: the system trust store */
    proven_u8str_view_t password;    /* never logged; the caller wipes it after connect */
    uint32_t            timeout_ms;
    /* JPEG and video decoders for the display; nullptr: none (those areas stay stale) */
    void              (*dec_attach)(void *dec, rs_display_state_t *disp);
    void               *dec;
    bool                opus;        /* let the server compress the sound; otherwise the exact samples come */
    uint32_t            video_mask;  /* RS_VIDEO_BIT of the stream codecs it decodes */
} rs_cli_conn_opts_t;

typedef struct rs_cli_chunk rs_cli_chunk_t;   /* an agent chunk waiting for a server token */

/* 16-bit samples as the guest plays them, or as they come out of Opus; the format is in rs_cli_sess_t.pb. */
typedef void (*rs_cli_sound_fn)(void *ctx, proven_mem_view_t pcm);

enum { RS_CLI_XFER_NONE = UINT32_MAX };   /* no answer from the agent yet */

typedef struct {
    proven_allocator_t alloc;
    bool               up;
    rs_ws_t            ws;
    rs_spice_channel_t main_ch;
    rs_spice_channel_t disp_ch;
    rs_spice_channel_t inp_ch;
    rs_display_state_t disp;
    rs_inputs_state_t  inputs;
    rs_input_tracker_t trk;

    uint32_t supported_mouse_modes;
    bool     abs_mouse;          /* client mouse mode: positions are guest pixels */
    bool     mm_requested;

    bool            agent_connected;
    bool            agent_started;
    uint32_t        agent_tokens;        /* chunks we may still send to the agent */
    uint32_t        agent_rx_pending;    /* chunks received, not yet given back as tokens */
    rs_vdagent_rx_t agent_rx;
    bool            agent_caps_known;
    uint32_t        agent_caps[2];
    rs_cli_chunk_t *tx_head;
    rs_cli_chunk_t *tx_tail;
    size_t          tx_bytes;

    proven_u8str_t  clip_out;          /* what clip-set offers the guest */
    bool            clip_offered;
    bool            clip_guest_new;    /* the guest copied text not read yet */
    bool            clip_asked;
    bool            clip_refused;
    proven_u8str_t  clip_in;           /* the answer to rs_cli_clip_request */
    bool            clip_in_ready;

    uint32_t        xfer_id;
    uint32_t        xfer_status;       /* RS_VD_AGENT_FILE_XFER_STATUS_*, or RS_CLI_XFER_NONE */

    bool               have_channels;
    uint32_t           channel_mask;
    bool               pb_up;
    char               pb_why[160];    /* why there is no sound channel */
    rs_spice_channel_t pb_ch;
    rs_audio_playback_state_t pb;
    rs_opus_t          pb_opus;
    uint64_t           pb_undecoded;   /* Opus packets that were not */
    rs_cli_sound_fn    sound_fn;
    void              *sound_ctx;
    /* a recording: its own ear for the sound, and a look at the screen after every pump */
    rs_cli_sound_fn    rec_sound_fn;
    void             (*rec_tick_fn)(void *ctx);
    void              *rec_ctx;

    uint64_t images_skipped;     /* images the Linux runner cannot decode yet (JPEG) */
    uint32_t            video_pref_due;  /* codec mask to ask for once the display channel is set up, 0 = nothing to send */
    char     err[256];           /* why the session went down (no secret in it) */
} rs_cli_sess_t;

/* Connects main, display and inputs. 0: up. 3: refused or failed (s->err says why; a wrong
 * password is reported as such). Never writes the password anywhere. */
int rs_cli_connect(rs_cli_sess_t *s, proven_allocator_t alloc, const rs_cli_conn_opts_t *o);

/* Reads what the server sent for up to `wait_ms` and answers it. False: the session went down. */
bool rs_cli_pump(rs_cli_sess_t *s, uint32_t wait_ms);

void rs_cli_close(rs_cli_sess_t *s);

/* The guest's primary screen, or nullptr before it has one. */
const rs_surface_t *rs_cli_screen(const rs_cli_sess_t *s);

bool rs_cli_key(rs_cli_sess_t *s, uint32_t scancode, bool down);
/* Absolute guest pixels: needs client mouse mode (the guest agent). */
bool rs_cli_mouse_pos(rs_cli_sess_t *s, uint32_t x, uint32_t y);
bool rs_cli_mouse_button(rs_cli_sess_t *s, uint8_t spice_button, bool down);
/* Releases every key and button still held. */
void rs_cli_release_all(rs_cli_sess_t *s);
/* Asks the guest agent for one monitor of w x h. False: no agent, or it could not be sent. */
bool rs_cli_resolution(rs_cli_sess_t *s, uint32_t w, uint32_t h);

/* The guest agent is there and has said what it can do. */
bool rs_cli_agent_ready(const rs_cli_sess_t *s);

/* Offers `text` (UTF-8) as the clipboard; the guest fetches it when something is pasted there, so
 * the session must be pumped then. */
bool rs_cli_clip_set(rs_cli_sess_t *s, proven_u8str_view_t text);
/* Asks for the text the guest copied (clip_guest_new); the answer sets clip_in_ready or clip_refused. */
bool rs_cli_clip_request(rs_cli_sess_t *s);

/* Starts a file; data may follow once xfer_status is CAN_SEND_DATA. */
bool rs_cli_upload_begin(rs_cli_sess_t *s, const char *name, uint64_t size);
bool rs_cli_upload_data(rs_cli_sess_t *s, proven_mem_view_t data);
void rs_cli_upload_cancel(rs_cli_sess_t *s);

#endif /* RUBRASPICE_CLI_SESS_H */
