/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WAV_H
#define RUBRASPICE_WAV_H

/* 16-bit PCM WAV files, and where a sound that starts and stops belongs on a recording's timeline. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RS_WAV_HEADER_SIZE = 44u };

/* False when the sizes do not fit the format. */
bool rs_wav_header(uint32_t rate, uint32_t channels, uint64_t frames, uint8_t out[RS_WAV_HEADER_SIZE]);

/* The largest sample value (0 to 32768) of little-endian 16-bit samples. */
uint32_t rs_wav_peak(const uint8_t *pcm, size_t bytes);

typedef struct {
    uint64_t total;     /* frames the recording gets */
    uint64_t written;
    bool     running;   /* packets follow each other; cleared when playback stops */
} rs_wav_line_t;

/* For a packet of `incoming` frames that arrives `elapsed` frames after the recording began: how much
 * silence goes first (only when playback had stopped) and how much of the packet still fits. Counts
 * both as written. */
void rs_wav_place(rs_wav_line_t *l, uint64_t elapsed, uint64_t incoming, uint64_t *silence, uint64_t *take);

#endif /* RUBRASPICE_WAV_H */
