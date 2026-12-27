/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_VIDEO_H
#define RUBRASPICE_VIDEO_H

/* Video stream codec negotiation: which codecs the client announces, the
 * order it asks the server for, and what a stream's codec says about the
 * server. Portable; the Win32 side supplies which decoders exist. */

#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bit for a codec in a codec mask (bit = RS_SPICE_VIDEO_CODEC_*). */
#define RS_VIDEO_BIT(codec) (1u << (unsigned)(codec))

enum { RS_VIDEO_CODEC_SLOTS = 8u, RS_VIDEO_PREF_MAX = 5u };

typedef enum {
    RS_VIDEO_VERDICT_NONE = 0,       /* nothing learned yet */
    RS_VIDEO_VERDICT_SERVER_GST,     /* a non-MJPEG stream: the server has GStreamer encoders */
    RS_VIDEO_VERDICT_SERVER_MJPEG,   /* MJPEG although something else was preferred */
    RS_VIDEO_VERDICT_MJPEG_ONLY,     /* MJPEG, and MJPEG was all the client asked for */
} rs_video_verdict_t;

/* Display channel caps announcing MULTI_CODEC and every decodable codec.
 * MJPEG is always included: it is decoded without Media Foundation. */
[[nodiscard]] uint32_t rs_video_display_caps(uint32_t decodable_mask);

/* Preferred order sent with PREFERRED_VIDEO_CODEC_TYPE: H.264, VP9, VP8,
 * HEVC, then MJPEG, skipping codecs not decodable or dropped after decode
 * failures. MJPEG is never dropped. Returns the count written (<= cap). */
[[nodiscard]] size_t rs_video_preference(
    uint32_t decodable_mask,
    uint32_t dropped_mask,
    uint8_t *out,
    size_t cap);

/* When PREFERRED_VIDEO_CODEC_TYPE may go out: not before the first message of the Display channel's own
 * (`msg_type` above the common ones) has come. spice-server (0.15.1, 0.16.0) handles what follows INIT
 * while it still sets the client up; with a video playing, the preference then stops a stream this client
 * has no part in yet, and the server crashes on a null pointer, the whole VM with it. */
[[nodiscard]] bool rs_video_may_send_preference(uint16_t msg_type);

/* What a new stream's codec says about the server, given the codec the
 * client put first. */
[[nodiscard]] rs_video_verdict_t rs_video_judge_stream(uint8_t stream_codec, uint8_t preferred_first);

/* Drop a codec after repeated decode failures: true when `codec` failed at
 * least `min_errors` times without one decoded frame, and is not MJPEG. */
[[nodiscard]] bool rs_video_should_drop(uint8_t codec, uint64_t errors, uint64_t frames, uint64_t min_errors);

/* Whether streams of a dropped codec keep coming although another one was asked for: the server has
 * nothing else to send, and that part of the screen stands still. One state per Display channel, zeroed
 * at connect, fed after every message. */
enum { RS_VIDEO_STUCK_WAIT_MS = 3000u, RS_VIDEO_STUCK_ERRORS = 10u };
typedef struct {
    uint64_t since_ms[RS_VIDEO_CODEC_SLOTS];   /* when the drop was first seen; 0 = not dropped */
    uint64_t base[RS_VIDEO_CODEC_SLOTS];       /* errors once the server had time to change; 0 = not yet */
} rs_video_stuck_t;
/* The codec that is stuck, or 0. */
[[nodiscard]] uint8_t rs_video_stuck(
    rs_video_stuck_t *st, uint32_t dropped_mask, const uint64_t errors[RS_VIDEO_CODEC_SLOTS], uint64_t now_ms);

/* Whether a decoded H.264/VP8/VP9/HEVC picture is BT.709, otherwise BT.601. GStreamer, which encodes for
 * spice-server, goes by the height alone (above 576 lines: BT.709), and VP8 has no field that says it.
 * MJPEG is always BT.601. */
[[nodiscard]] bool rs_video_is_bt709(uint32_t height);

/* "H.264", "MJPEG", ... ; "codec N" text is never returned (unknown -> "unknown"). */
[[nodiscard]] const char *rs_video_codec_name(uint8_t codec);

/* Short text for Session Info and the Guest Setup status. */
[[nodiscard]] const char *rs_video_verdict_text(rs_video_verdict_t v);

/* "MJPEG, H.264, VP9" for a mask, in preference order; returns `out`. */
const char *rs_video_mask_text(uint32_t mask, char *out, size_t cap);

/* What a server's Display channel caps say about video, for the log:
 * "can send MJPEG, H.264; codec preference yes; stream reports yes". */
const char *rs_video_server_caps_text(uint32_t channel_caps, char *out, size_t cap);

#endif /* RUBRASPICE_VIDEO_H */
