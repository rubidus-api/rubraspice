/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_OPUS_H
#define RUBRASPICE_OPUS_H

/* Opus sound of the Playback and Record channels, with the libopus in vendor/opus (R4.3, D25). */

#include "proven/allocator.h"
#include "proven/memory.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_OPUS_MAX_FRAMES = 5760u,   /* 120 ms at 48 kHz, the longest packet there is */
    RS_OPUS_MAX_PACKET = 1275u * 6u + 7u,
};

/* Zero it before the first use. The state is made at the first packet and again for another format. */
typedef struct {
    proven_allocator_t alloc;
    void              *st;
    uint32_t           rate, channels;
} rs_opus_t;

/* 8, 12, 16, 24 or 48 kHz, one or two channels. */
[[nodiscard]] bool rs_opus_format_ok(uint32_t rate, uint32_t channels);

/* One packet to interleaved 16-bit samples. Returns the frames, 0 when it cannot be decoded.
 * `out` holds RS_OPUS_MAX_FRAMES * channels samples. */
[[nodiscard]] size_t rs_opus_decode(rs_opus_t *o, proven_allocator_t alloc, uint32_t rate, uint32_t channels,
                                    proven_mem_view_t packet, int16_t *out);

/* spice-server takes at most 480 frames in a packet and ends the channel on a longer one: 10 ms. */
[[nodiscard]] uint32_t rs_opus_encode_frames(uint32_t rate);
/* rs_opus_encode_frames(rate) frames to one packet. Returns its bytes, 0 on failure. Do not use one
 * rs_opus_t for both directions. */
[[nodiscard]] size_t rs_opus_encode(rs_opus_t *o, proven_allocator_t alloc, uint32_t rate, uint32_t channels,
                                    const int16_t *pcm, uint8_t *out, size_t cap);

void rs_opus_close(rs_opus_t *o);

#endif /* RUBRASPICE_OPUS_H */
