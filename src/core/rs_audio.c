/* SPDX-License-Identifier: MIT */
#include "rs_audio.h"
#include "rs_wire.h"

#include <math.h>
#include <string.h>

static proven_err_t rs_audio_parse_volume(
    proven_mem_view_t body,
    uint8_t *out_n,
    uint16_t out_vol[RS_AUDIO_MAX_VOL_CHANNELS]) {
    if (body.size < 1u || body.ptr == nullptr) return PROVEN_ERR_INVALID_FORMAT;
    uint8_t n = body.ptr[0];
    size_t need = 1u + (size_t)n * 2u;
    if (body.size < need) return PROVEN_ERR_INVALID_FORMAT;
    uint8_t copy_n = (n <= RS_AUDIO_MAX_VOL_CHANNELS) ? n : RS_AUDIO_MAX_VOL_CHANNELS;
    for (uint8_t i = 0u; i < copy_n; ++i) {
        out_vol[i] = rs_get_u16_le(body.ptr + 1u + (size_t)i * 2u);
    }
    *out_n = copy_n;
    return PROVEN_OK;
}

void rs_audio_playback_init(rs_audio_playback_state_t *st) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
    st->mode = RS_SPICE_AUDIO_DATA_MODE_RAW;
}

proven_err_t rs_audio_playback_handle_msg(
    rs_audio_playback_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body,
    const rs_audio_playback_cbs_t *cbs,
    void *cb_ctx) {
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (body.size > 0u && body.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    switch (msg_type) {
    case RS_SPICE_MSG_PLAYBACK_MODE: {
        if (body.size < 6u) return PROVEN_ERR_INVALID_FORMAT;
        (void)rs_get_u32_le(body.ptr + 0u);
        uint16_t mode = rs_get_u16_le(body.ptr + 4u);
        if (mode == RS_SPICE_AUDIO_DATA_MODE_INVALID) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        if (mode != RS_SPICE_AUDIO_DATA_MODE_RAW && mode != RS_SPICE_AUDIO_DATA_MODE_OPUS) {
            return PROVEN_ERR_UNSUPPORTED;
        }
        st->mode = mode;
        if (cbs != nullptr && cbs->on_mode != nullptr) {
            cbs->on_mode(cb_ctx, mode);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_PLAYBACK_START: {
        if (body.size < 10u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t channels = rs_get_u32_le(body.ptr + 0u);
        uint16_t fmt = rs_get_u16_le(body.ptr + 4u);
        uint32_t freq = rs_get_u32_le(body.ptr + 6u);
        if (channels < 1u || channels > RS_AUDIO_MAX_CHANNELS ||
            fmt != RS_SPICE_AUDIO_FMT_S16 ||
            freq < RS_AUDIO_MIN_FREQ || freq > RS_AUDIO_MAX_FREQ) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        st->started = true;
        st->channels = channels;
        st->format = fmt;
        st->frequency = freq;
        if (cbs != nullptr && cbs->on_start != nullptr) {
            cbs->on_start(cb_ctx, channels, freq, st->mode);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_PLAYBACK_STOP:
        st->started = false;
        if (cbs != nullptr && cbs->on_stop != nullptr) {
            cbs->on_stop(cb_ctx);
        }
        return PROVEN_OK;

    case RS_SPICE_MSG_PLAYBACK_DATA: {
        if (body.size < 4u || body.size > RS_AUDIO_MAX_PACKET_BYTES) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint32_t time_ms = rs_get_u32_le(body.ptr + 0u);
        proven_mem_view_t payload = {
            .ptr = body.ptr + 4u,
            .size = body.size - 4u,
        };
        ++st->packets_rx;
        st->bytes_rx += (uint64_t)payload.size;
        if (st->mode == RS_SPICE_AUDIO_DATA_MODE_RAW && st->channels > 0u) {
            st->frames_rx += (uint64_t)(payload.size / ((size_t)st->channels * 2u));
        }
        if (payload.size > 0u && cbs != nullptr && cbs->on_data != nullptr) {
            cbs->on_data(cb_ctx, time_ms, st->mode, payload);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_PLAYBACK_VOLUME: {
        proven_err_t err = rs_audio_parse_volume(body, &st->nvolume, st->volume);
        if (!proven_is_ok(err)) return err;
        if (cbs != nullptr && cbs->on_volume != nullptr) {
            cbs->on_volume(cb_ctx, st->nvolume, st->volume);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_PLAYBACK_MUTE:
        if (body.size < 1u) return PROVEN_ERR_INVALID_FORMAT;
        st->muted = (body.ptr[0] != 0u);
        if (cbs != nullptr && cbs->on_mute != nullptr) {
            cbs->on_mute(cb_ctx, st->muted);
        }
        return PROVEN_OK;

    case RS_SPICE_MSG_PLAYBACK_LATENCY:
        if (body.size < 4u) return PROVEN_ERR_INVALID_FORMAT;
        st->latency_ms = rs_get_u32_le(body.ptr + 0u);
        return PROVEN_OK;

    default:
        return PROVEN_OK;
    }
}

void rs_audio_record_init(rs_audio_record_state_t *st) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
    st->mode = RS_SPICE_AUDIO_DATA_MODE_RAW;
}

proven_err_t rs_audio_record_handle_msg(
    rs_audio_record_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body,
    const rs_audio_record_cbs_t *cbs,
    void *cb_ctx) {
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (body.size > 0u && body.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    switch (msg_type) {
    case RS_SPICE_MSG_RECORD_START: {
        if (body.size < 10u) return PROVEN_ERR_INVALID_FORMAT;
        uint32_t channels = rs_get_u32_le(body.ptr + 0u);
        uint16_t fmt = rs_get_u16_le(body.ptr + 4u);
        uint32_t freq = rs_get_u32_le(body.ptr + 6u);
        if (channels < 1u || channels > RS_AUDIO_MAX_CHANNELS ||
            fmt != RS_SPICE_AUDIO_FMT_S16 ||
            freq < RS_AUDIO_MIN_FREQ || freq > RS_AUDIO_MAX_FREQ) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        st->started = true;
        st->channels = channels;
        st->format = fmt;
        st->frequency = freq;
        if (cbs != nullptr && cbs->on_start != nullptr) {
            cbs->on_start(cb_ctx, channels, freq);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_RECORD_STOP:
        st->started = false;
        if (cbs != nullptr && cbs->on_stop != nullptr) {
            cbs->on_stop(cb_ctx);
        }
        return PROVEN_OK;

    case RS_SPICE_MSG_RECORD_VOLUME: {
        proven_err_t err = rs_audio_parse_volume(body, &st->nvolume, st->volume);
        if (!proven_is_ok(err)) return err;
        if (cbs != nullptr && cbs->on_volume != nullptr) {
            cbs->on_volume(cb_ctx, st->nvolume, st->volume);
        }
        return PROVEN_OK;
    }

    case RS_SPICE_MSG_RECORD_MUTE:
        if (body.size < 1u) return PROVEN_ERR_INVALID_FORMAT;
        st->muted = (body.ptr[0] != 0u);
        if (cbs != nullptr && cbs->on_mute != nullptr) {
            cbs->on_mute(cb_ctx, st->muted);
        }
        return PROVEN_OK;

    default:
        return PROVEN_OK;
    }
}

void rs_audio_encode_record_mode(uint32_t time_ms, uint16_t mode, uint8_t out6[6]) {
    if (out6 == nullptr) return;
    rs_put_u32_le(out6 + 0u, time_ms);
    rs_put_u16_le(out6 + 4u, mode);
}

void rs_audio_encode_record_start_mark(uint32_t time_ms, uint8_t out4[4]) {
    if (out4 == nullptr) return;
    rs_put_u32_le(out4 + 0u, time_ms);
}

proven_err_t rs_audio_encode_record_data(
    uint32_t time_ms,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > 0u && payload.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > RS_AUDIO_MAX_PACKET_BYTES - 4u) return PROVEN_ERR_OUT_OF_BOUNDS;
    size_t total = 4u + payload.size;
    if (cap < total) return PROVEN_ERR_OUT_OF_BOUNDS;
    rs_put_u32_le(out + 0u, time_ms);
    if (payload.size > 0u) {
        memcpy(out + 4u, payload.ptr, payload.size);
    }
    *out_len = total;
    return PROVEN_OK;
}

const char *rs_audio_mode_name(uint16_t mode) {
    switch (mode) {
    case RS_SPICE_AUDIO_DATA_MODE_RAW:        return "PCM";
    case RS_SPICE_AUDIO_DATA_MODE_OPUS:       return "Opus";
    case RS_SPICE_AUDIO_DATA_MODE_CELT_0_5_1: return "CELT";
    default:                                  return "unknown";
    }
}

float rs_audio_volume_to_float(uint8_t nchannels, const uint16_t *vol) {
    if (nchannels == 0u || vol == nullptr) return 1.0f;
    uint32_t sum = 0u;
    for (uint8_t i = 0u; i < nchannels; ++i) {
        sum += (uint32_t)vol[i];
    }
    float avg = (float)sum / ((float)nchannels * 65535.0f);
    if (avg < 0.0f) avg = 0.0f;
    if (avg > 1.0f) avg = 1.0f;
    return avg;
}

static uint32_t rs_audio_ms_frames(uint32_t rate, uint32_t ms) { return (uint32_t)((uint64_t)rate * ms / 1000u); }

rs_audio_out_plan_t rs_audio_plan_out(
    rs_audio_out_queue_t *q, uint32_t queued, uint32_t buffer, uint32_t rate, size_t incoming) {
    rs_audio_out_plan_t plan = { 0 };
    if (q == nullptr) return plan;
    uint32_t lead = rs_audio_ms_frames(rate, RS_AUDIO_OUT_LEAD_MS);

    if (q->watched == 0u || queued < q->low) q->low = queued;
    q->watched += incoming;
    if (q->watched >= rs_audio_ms_frames(rate, RS_AUDIO_OUT_WATCH_MS)) {
        if (q->low > lead + rs_audio_ms_frames(rate, RS_AUDIO_OUT_SPARE_MS)) q->skip = q->low - lead;
        q->watched = 0u;
    }
    if (queued == 0u) q->skip = 0u;
    if (q->skip > 0u) {
        q->skip -= incoming < q->skip ? (uint32_t)incoming : q->skip;
        return plan;
    }

    uint32_t limit = rs_audio_ms_frames(rate, RS_AUDIO_OUT_MAX_MS);
    if (limit > buffer) limit = buffer;
    if (queued >= limit) return plan;
    uint32_t room = limit - queued;
    if (queued == 0u) {
        plan.silence = lead < room / 2u ? lead : room / 2u;   /* a small device buffer still takes sound */
        room -= plan.silence;
    }
    plan.frames = incoming < room ? (uint32_t)incoming : room;
    return plan;
}

size_t rs_audio_pcm_s16_to_f32(
    const int16_t *src,
    size_t frames,
    uint32_t src_ch,
    float *dst,
    uint32_t dst_ch) {
    if (src == nullptr || dst == nullptr || frames == 0u || src_ch == 0u || dst_ch == 0u) {
        return 0u;
    }
    for (size_t i = 0u; i < frames; ++i) {
        if (src_ch == 1u && dst_ch == 1u) {
            dst[i] = (float)src[i] / 32768.0f;
        } else if (src_ch == 1u && dst_ch == 2u) {
            float s = (float)src[i] / 32768.0f;
            dst[i * 2u + 0u] = s;
            dst[i * 2u + 1u] = s;
        } else if (src_ch == 2u && dst_ch == 1u) {
            int32_t avg = ((int32_t)src[i * 2u + 0u] + (int32_t)src[i * 2u + 1u]) / 2;
            dst[i] = (float)avg / 32768.0f;
        } else {
            for (uint32_t c = 0u; c < dst_ch; ++c) {
                uint32_t sc = (c < src_ch) ? c : 0u;
                dst[i * (size_t)dst_ch + c] = (float)src[i * (size_t)src_ch + sc] / 32768.0f;
            }
        }
    }
    return frames;
}

static int16_t rs_f32_to_s16_sample(float v) {
    if (!isfinite(v)) return 0;
    if (v >= 1.0f) return 32767;
    if (v <= -1.0f) return -32768;
    float scaled = v * 32768.0f;
    int32_t s = (scaled >= 0.0f) ? (int32_t)(scaled + 0.5f) : (int32_t)(scaled - 0.5f);
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return (int16_t)s;
}

size_t rs_audio_pcm_f32_to_s16(
    const float *src,
    size_t frames,
    uint32_t src_ch,
    int16_t *dst,
    uint32_t dst_ch) {
    if (src == nullptr || dst == nullptr || frames == 0u || src_ch == 0u || dst_ch == 0u) {
        return 0u;
    }
    for (size_t i = 0u; i < frames; ++i) {
        if (src_ch == 1u && dst_ch == 1u) {
            dst[i] = rs_f32_to_s16_sample(src[i]);
        } else if (src_ch == 1u && dst_ch == 2u) {
            int16_t s = rs_f32_to_s16_sample(src[i]);
            dst[i * 2u + 0u] = s;
            dst[i * 2u + 1u] = s;
        } else if (src_ch == 2u && dst_ch == 1u) {
            float l = isfinite(src[i * 2u + 0u]) ? src[i * 2u + 0u] : 0.0f;
            float r = isfinite(src[i * 2u + 1u]) ? src[i * 2u + 1u] : 0.0f;
            dst[i] = rs_f32_to_s16_sample(0.5f * (l + r));
        } else {
            for (uint32_t c = 0u; c < dst_ch; ++c) {
                uint32_t sc = (c < src_ch) ? c : 0u;
                dst[i * (size_t)dst_ch + c] = rs_f32_to_s16_sample(src[i * (size_t)src_ch + sc]);
            }
        }
    }
    return frames;
}
