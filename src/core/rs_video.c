/* SPDX-License-Identifier: MIT */
#include "rs_video.h"

#include <stdio.h>
#include <string.h>

/* Codecs in the order RubraSpice prefers them. H.264 first: every Windows
 * has its decoder, and GStreamer servers commonly have an encoder. */
static const uint8_t k_rs_video_order[RS_VIDEO_PREF_MAX] = {
    RS_SPICE_VIDEO_CODEC_H264,
    RS_SPICE_VIDEO_CODEC_VP9,
    RS_SPICE_VIDEO_CODEC_VP8,
    RS_SPICE_VIDEO_CODEC_H265,
    RS_SPICE_VIDEO_CODEC_MJPEG,
};

static uint32_t rs_video_cap_of(uint8_t codec) {
    switch (codec) {
    case RS_SPICE_VIDEO_CODEC_MJPEG: return 1u << RS_SPICE_DISPLAY_CAP_CODEC_MJPEG;
    case RS_SPICE_VIDEO_CODEC_VP8:   return 1u << RS_SPICE_DISPLAY_CAP_CODEC_VP8;
    case RS_SPICE_VIDEO_CODEC_H264:  return 1u << RS_SPICE_DISPLAY_CAP_CODEC_H264;
    case RS_SPICE_VIDEO_CODEC_VP9:   return 1u << RS_SPICE_DISPLAY_CAP_CODEC_VP9;
    case RS_SPICE_VIDEO_CODEC_H265:  return 1u << RS_SPICE_DISPLAY_CAP_CODEC_H265;
    default: return 0u;
    }
}

uint32_t rs_video_display_caps(uint32_t decodable_mask) {
    uint32_t caps = (1u << RS_SPICE_DISPLAY_CAP_MULTI_CODEC) |
                    (1u << RS_SPICE_DISPLAY_CAP_CODEC_MJPEG);
    for (size_t i = 0u; i < RS_VIDEO_PREF_MAX; ++i) {
        uint8_t c = k_rs_video_order[i];
        if ((decodable_mask & RS_VIDEO_BIT(c)) != 0u) caps |= rs_video_cap_of(c);
    }
    return caps;
}

size_t rs_video_preference(uint32_t decodable_mask, uint32_t dropped_mask, uint8_t *out, size_t cap) {
    if (out == nullptr) return 0u;
    size_t n = 0u;
    for (size_t i = 0u; i < RS_VIDEO_PREF_MAX && n < cap; ++i) {
        uint8_t c = k_rs_video_order[i];
        bool usable = (c == RS_SPICE_VIDEO_CODEC_MJPEG) ||
                      ((decodable_mask & RS_VIDEO_BIT(c)) != 0u && (dropped_mask & RS_VIDEO_BIT(c)) == 0u);
        if (usable) out[n++] = c;
    }
    return n;
}

rs_video_verdict_t rs_video_judge_stream(uint8_t stream_codec, uint8_t preferred_first) {
    if (stream_codec == 0u) return RS_VIDEO_VERDICT_NONE;
    /* SPICE's own encoder does MJPEG only; anything else came from GStreamer. */
    if (stream_codec != RS_SPICE_VIDEO_CODEC_MJPEG) return RS_VIDEO_VERDICT_SERVER_GST;
    if (preferred_first != 0u && preferred_first != RS_SPICE_VIDEO_CODEC_MJPEG) {
        return RS_VIDEO_VERDICT_SERVER_MJPEG;
    }
    return RS_VIDEO_VERDICT_MJPEG_ONLY;
}

bool rs_video_should_drop(uint8_t codec, uint64_t errors, uint64_t frames, uint64_t min_errors) {
    if (codec == RS_SPICE_VIDEO_CODEC_MJPEG || codec >= RS_VIDEO_CODEC_SLOTS) return false;
    return frames == 0u && min_errors > 0u && errors >= min_errors;
}

uint8_t rs_video_stuck(
    rs_video_stuck_t *st, uint32_t dropped_mask, const uint64_t errors[RS_VIDEO_CODEC_SLOTS], uint64_t now_ms) {
    if (st == nullptr || errors == nullptr) return 0u;
    for (uint8_t c = 1u; c < RS_VIDEO_CODEC_SLOTS; ++c) {
        if ((dropped_mask & RS_VIDEO_BIT(c)) == 0u) continue;
        if (st->since_ms[c] == 0u) st->since_ms[c] = now_ms != 0u ? now_ms : 1u;
        if (now_ms - st->since_ms[c] < RS_VIDEO_STUCK_WAIT_MS || errors[c] == 0u) continue;
        if (st->base[c] == 0u) st->base[c] = errors[c];
        if (errors[c] - st->base[c] >= RS_VIDEO_STUCK_ERRORS) return c;
    }
    return 0u;
}

const char *rs_video_codec_name(uint8_t codec) {
    switch (codec) {
    case RS_SPICE_VIDEO_CODEC_MJPEG: return "MJPEG";
    case RS_SPICE_VIDEO_CODEC_VP8:   return "VP8";
    case RS_SPICE_VIDEO_CODEC_H264:  return "H.264";
    case RS_SPICE_VIDEO_CODEC_VP9:   return "VP9";
    case RS_SPICE_VIDEO_CODEC_H265:  return "HEVC";
    default: return "unknown";
    }
}

const char *rs_video_verdict_text(rs_video_verdict_t v) {
    switch (v) {
    case RS_VIDEO_VERDICT_SERVER_GST:   return "has GStreamer encoders";
    case RS_VIDEO_VERDICT_SERVER_MJPEG: return "sends MJPEG only (likely no GStreamer encoder)";
    case RS_VIDEO_VERDICT_MJPEG_ONLY:   return "sends MJPEG (nothing else asked for)";
    case RS_VIDEO_VERDICT_NONE:
    default:                            return "unknown until a video stream starts";
    }
}

const char *rs_video_mask_text(uint32_t mask, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return "";
    out[0] = '\0';
    size_t len = 0u;
    for (size_t i = 0u; i < RS_VIDEO_PREF_MAX; ++i) {
        uint8_t c = k_rs_video_order[i];
        if ((mask & RS_VIDEO_BIT(c)) == 0u) continue;
        int w = snprintf(out + len, cap - len, "%s%s", len > 0u ? ", " : "", rs_video_codec_name(c));
        if (w < 0 || (size_t)w >= cap - len) break;
        len += (size_t)w;
    }
    if (len == 0u) snprintf(out, cap, "none");
    return out;
}

const char *rs_video_server_caps_text(uint32_t channel_caps, char *out, size_t cap) {
    if (out == nullptr || cap == 0u) return "";
    uint32_t mask = 0u;
    for (size_t i = 0u; i < RS_VIDEO_PREF_MAX; ++i) {
        if ((channel_caps & rs_video_cap_of(k_rs_video_order[i])) != 0u) mask |= RS_VIDEO_BIT(k_rs_video_order[i]);
    }
    char codecs[96];
    (void)snprintf(out, cap, "%s%s; codec preference %s; stream reports %s",
                   mask != 0u ? "can send " : "names no codecs",
                   mask != 0u ? rs_video_mask_text(mask, codecs, sizeof(codecs)) : "",
                   (channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_VIDEO_CODEC_TYPE)) != 0u ? "yes" : "no",
                   (channel_caps & (1u << RS_SPICE_DISPLAY_CAP_STREAM_REPORT)) != 0u ? "yes" : "no");
    return out;
}

bool rs_video_may_send_preference(uint16_t msg_type) { return msg_type >= RS_SPICE_MSG_DISPLAY_MODE; }

bool rs_video_is_bt709(uint32_t height) { return height > 576u; }
