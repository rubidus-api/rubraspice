/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_AUDIO_H
#define RUBRASPICE_WIN_AUDIO_H

#ifdef _WIN32

#include "proven/allocator.h"
#include "proven/memory.h"
#include "proven/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *impl;
} rs_win_audio_out_t;

typedef struct {
    void *impl;
} rs_win_audio_in_t;

bool rs_win_audio_probe_opus_decoder(void);
bool rs_win_audio_probe_opus_encoder(void);

void rs_win_audio_out_init(rs_win_audio_out_t *out, proven_allocator_t alloc);
void rs_win_audio_out_destroy(rs_win_audio_out_t *out);
bool rs_win_audio_out_start(
    rs_win_audio_out_t *out,
    uint32_t channels,
    uint32_t frequency,
    uint16_t mode);
void rs_win_audio_out_stop(rs_win_audio_out_t *out);
void rs_win_audio_out_set_mode(rs_win_audio_out_t *out, uint16_t mode);
void rs_win_audio_out_set_volume(rs_win_audio_out_t *out, float level);
void rs_win_audio_out_set_mute(rs_win_audio_out_t *out, bool muted);
void rs_win_audio_out_write(
    rs_win_audio_out_t *out,
    uint16_t mode,
    proven_mem_view_t payload);

void rs_win_audio_in_init(rs_win_audio_in_t *in, proven_allocator_t alloc);
void rs_win_audio_in_destroy(rs_win_audio_in_t *in);
bool rs_win_audio_in_start(
    rs_win_audio_in_t *in,
    uint32_t channels,
    uint32_t frequency,
    bool try_opus,
    uint16_t *out_mode);
void rs_win_audio_in_stop(rs_win_audio_in_t *in);
void rs_win_audio_in_set_mute(rs_win_audio_in_t *in, bool muted);
bool rs_win_audio_in_read_packet(
    rs_win_audio_in_t *in,
    uint8_t *out_buf,
    size_t cap,
    size_t *out_len);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_AUDIO_H */
