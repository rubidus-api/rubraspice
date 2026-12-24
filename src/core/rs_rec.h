/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_REC_H
#define RUBRASPICE_REC_H

/* What a screen recording needs besides an encoder (R6.7): when a picture is due, where a sound
 * belongs on the timeline, and the picture as the encoders take it. Pure: no I/O, no clock. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_REC_FPS_DEFAULT = 15u,
    RS_REC_FPS_MAX = 30u,
    RS_REC_MIN_SIDE = 16u,       /* smaller pictures some encoders refuse */
    RS_REC_CHANNELS = 2u,        /* the recording's sound is always 16-bit stereo */
};

/* Pictures still to be written `elapsed_ms` after the start, when `written` are. The first is due at 0;
 * more than one when the last look was longer ago than a picture lasts. */
uint64_t rs_rec_due(uint32_t fps, uint64_t elapsed_ms, uint64_t written);

/* The bytes of a w x h NV12 picture; 0 when a side is odd, too small or above 16384. */
size_t rs_rec_nv12_size(uint32_t w, uint32_t h);

/* The region x, y, w, h (inside the image, w and h even) of a 32-bit BGRX image as NV12: BT.709,
 * limited range, each chroma sample the mean of its four pixels. `out` has rs_rec_nv12_size bytes. */
void rs_rec_nv12(const uint8_t *bgrx, size_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t *out);

typedef struct {
    uint32_t rate;        /* of the recording */
    uint64_t written;     /* frames so far, silence included */
    bool     running;     /* packets follow each other; the caller clears it when playback stops */
    /* conversion from the guest's rate, linear */
    uint32_t src_rate;
    uint64_t frac;
    int16_t  prev[RS_REC_CHANNELS];
} rs_rec_sound_t;

/* Both count what they return as written. `elapsed` is the time since the start in frames.
 * Silence that goes before a packet arriving now: up to now when playback had stopped, else none. */
uint64_t rs_rec_sound_gap(rs_rec_sound_t *s, uint64_t elapsed);
/* Silence to add when nothing arrives, so that the sound never lags the picture by more than 1/4 s
 * (an encoder waits for the stream that is behind). */
uint64_t rs_rec_sound_pad(rs_rec_sound_t *s, uint64_t elapsed);

/* The packet is more than 1/2 s ahead of the clock: leave it out, or sound and picture drift apart. */
bool rs_rec_sound_ahead(const rs_rec_sound_t *s, uint64_t elapsed);

/* Frames rs_rec_sound_convert may give for `frames` at `rate`. */
size_t rs_rec_sound_cap(const rs_rec_sound_t *s, size_t frames, uint32_t rate);

/* Little-endian 16-bit samples, 1 or 2 channels, to little-endian stereo at the recording's rate.
 * Returns the frames in `out` and counts them as written. */
size_t rs_rec_sound_convert(rs_rec_sound_t *s, const uint8_t *pcm, size_t frames, uint32_t channels, uint32_t rate,
                            uint8_t *out);

#endif /* RUBRASPICE_REC_H */
