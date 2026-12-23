/* SPDX-License-Identifier: MIT */
#include "rs_wav.h"

#include "rs_wire.h"

#include <string.h>

bool rs_wav_header(uint32_t rate, uint32_t channels, uint64_t frames, uint8_t out[RS_WAV_HEADER_SIZE]) {
    if (out == nullptr || rate == 0u || rate > 384000u || channels == 0u || channels > 8u) return false;
    uint32_t align = channels * 2u;
    if (frames > (UINT32_MAX - 36u) / align) return false;
    uint32_t data = (uint32_t)(frames * align);
    memcpy(out, "RIFF", 4u);
    rs_put_u32_le(out + 4, 36u + data);
    memcpy(out + 8, "WAVEfmt ", 8u);
    rs_put_u32_le(out + 16, 16u);
    rs_put_u16_le(out + 20, 1u);   /* PCM */
    rs_put_u16_le(out + 22, (uint16_t)channels);
    rs_put_u32_le(out + 24, rate);
    rs_put_u32_le(out + 28, rate * align);
    rs_put_u16_le(out + 32, (uint16_t)align);
    rs_put_u16_le(out + 34, 16u);
    memcpy(out + 36, "data", 4u);
    rs_put_u32_le(out + 40, data);
    return true;
}

uint32_t rs_wav_peak(const uint8_t *pcm, size_t bytes) {
    uint32_t peak = 0u;
    for (size_t i = 0u; pcm != nullptr && i + 1u < bytes; i += 2u) {
        int32_t v = (int16_t)rs_get_u16_le(pcm + i);
        uint32_t a = (uint32_t)(v < 0 ? -v : v);
        if (a > peak) peak = a;
    }
    return peak;
}

void rs_wav_place(rs_wav_line_t *l, uint64_t elapsed, uint64_t incoming, uint64_t *silence, uint64_t *take) {
    if (elapsed > l->total) elapsed = l->total;
    *silence = (!l->running && elapsed > l->written) ? elapsed - l->written : 0u;
    l->written += *silence;
    l->running = true;
    uint64_t room = l->total - l->written;
    *take = incoming < room ? incoming : room;
    l->written += *take;
}
