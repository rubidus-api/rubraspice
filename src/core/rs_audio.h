/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_AUDIO_H
#define RUBRASPICE_AUDIO_H

#include "rs_spice_proto.h"

#include "proven/error.h"
#include "proven/memory.h"
#include "proven/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_AUDIO_MIN_FREQ         = 8000u,
    RS_AUDIO_MAX_FREQ         = 192000u,
    RS_AUDIO_MAX_CHANNELS     = 2u,
    RS_AUDIO_MAX_VOL_CHANNELS = 8u,
    RS_AUDIO_MAX_PACKET_BYTES = (1024u * 1024u),
};

typedef struct {
    void (*on_start)(void *ctx, uint32_t channels, uint32_t frequency, uint16_t mode);
    void (*on_stop)(void *ctx);
    void (*on_mode)(void *ctx, uint16_t mode);
    void (*on_data)(void *ctx, uint32_t time_ms, uint16_t mode, proven_mem_view_t payload);
    void (*on_volume)(void *ctx, uint8_t nchannels, const uint16_t *vol);
    void (*on_mute)(void *ctx, bool muted);
} rs_audio_playback_cbs_t;

typedef struct {
    bool     started;
    uint16_t mode;
    uint32_t channels;
    uint16_t format;
    uint32_t frequency;
    bool     muted;
    uint8_t  nvolume;
    uint16_t volume[RS_AUDIO_MAX_VOL_CHANNELS];
    uint32_t latency_ms;
    uint64_t packets_rx;
    uint64_t bytes_rx;
    uint64_t frames_rx;
} rs_audio_playback_state_t;

typedef struct {
    void (*on_start)(void *ctx, uint32_t channels, uint32_t frequency);
    void (*on_stop)(void *ctx);
    void (*on_volume)(void *ctx, uint8_t nchannels, const uint16_t *vol);
    void (*on_mute)(void *ctx, bool muted);
} rs_audio_record_cbs_t;

typedef struct {
    bool     started;
    uint16_t mode;
    uint32_t channels;
    uint16_t format;
    uint32_t frequency;
    bool     muted;
    uint8_t  nvolume;
    uint16_t volume[RS_AUDIO_MAX_VOL_CHANNELS];
    uint64_t packets_tx;
    uint64_t bytes_tx;
} rs_audio_record_state_t;

void rs_audio_playback_init(rs_audio_playback_state_t *st);

proven_err_t rs_audio_playback_handle_msg(
    rs_audio_playback_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body,
    const rs_audio_playback_cbs_t *cbs,
    void *cb_ctx);

void rs_audio_record_init(rs_audio_record_state_t *st);

proven_err_t rs_audio_record_handle_msg(
    rs_audio_record_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body,
    const rs_audio_record_cbs_t *cbs,
    void *cb_ctx);

void rs_audio_encode_record_mode(uint32_t time_ms, uint16_t mode, uint8_t out6[6]);
void rs_audio_encode_record_start_mark(uint32_t time_ms, uint8_t out4[4]);
proven_err_t rs_audio_encode_record_data(
    uint32_t time_ms,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

const char *rs_audio_mode_name(uint16_t mode);
float rs_audio_volume_to_float(uint8_t nchannels, const uint16_t *vol);

size_t rs_audio_pcm_s16_to_f32(
    const int16_t *src,
    size_t frames,
    uint32_t src_ch,
    float *dst,
    uint32_t dst_ch);

size_t rs_audio_pcm_f32_to_s16(
    const float *src,
    size_t frames,
    uint32_t src_ch,
    int16_t *dst,
    uint32_t dst_ch);

#endif /* RUBRASPICE_AUDIO_H */
