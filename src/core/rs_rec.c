/* SPDX-License-Identifier: MIT */
#include "rs_rec.h"

#include "rs_wire.h"

uint64_t rs_rec_due(uint32_t fps, uint64_t elapsed_ms, uint64_t written) {
    uint64_t want = elapsed_ms * fps / 1000u + 1u;
    return want > written ? want - written : 0u;
}

size_t rs_rec_nv12_size(uint32_t w, uint32_t h) {
    if (w < RS_REC_MIN_SIDE || h < RS_REC_MIN_SIDE || w > 16384u || h > 16384u || ((w | h) & 1u) != 0u) return 0u;
    return (size_t)w * h / 2u * 3u;
}

void rs_rec_nv12(const uint8_t *bgrx, size_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t *out) {
    uint8_t *uv = out + (size_t)w * h;
    for (uint32_t row = 0u; row < h; row += 2u) {
        const uint8_t *p0 = bgrx + (size_t)(y + row) * stride + (size_t)x * 4u;
        const uint8_t *p1 = p0 + stride;
        uint8_t *y0 = out + (size_t)row * w, *y1 = y0 + w;
        for (uint32_t col = 0u; col < w; col += 2u, p0 += 8, p1 += 8, uv += 2) {
            const uint8_t *q[4] = { p0, p0 + 4, p1, p1 + 4 };
            uint8_t *yo[4] = { y0 + col, y0 + col + 1u, y1 + col, y1 + col + 1u };
            int32_t b = 0, g = 0, r = 0;
            for (int i = 0; i < 4; ++i) {
                /* 219/255 of 0.2126, 0.7152, 0.0722 in 1/65536 */
                *yo[i] = (uint8_t)(16 + ((11966 * q[i][2] + 40254 * q[i][1] + 4064 * q[i][0] + 32768) >> 16));
                b += q[i][0];
                g += q[i][1];
                r += q[i][2];
            }
            /* 224/255 of the BT.709 differences, summed over four pixels, in 1/262144 */
            uv[0] = (uint8_t)((-6596 * r - 22189 * g + 28784 * b + (int32_t)(128 * 262144) + 131072) >> 18);
            uv[1] = (uint8_t)((28784 * r - 26145 * g - 2639 * b + (int32_t)(128 * 262144) + 131072) >> 18);
        }
    }
}

uint64_t rs_rec_sound_gap(rs_rec_sound_t *s, uint64_t elapsed) {
    uint64_t gap = !s->running && elapsed > s->written ? elapsed - s->written : 0u;
    s->running = true;
    s->written += gap;
    return gap;
}

uint64_t rs_rec_sound_pad(rs_rec_sound_t *s, uint64_t elapsed) {
    uint64_t slack = s->rate / 4u;
    if (elapsed <= s->written + slack) return 0u;
    uint64_t pad = elapsed - slack - s->written;
    s->written += pad;
    return pad;
}

bool rs_rec_sound_ahead(const rs_rec_sound_t *s, uint64_t elapsed) {
    return s->written > elapsed + s->rate / 2u;
}

size_t rs_rec_sound_cap(const rs_rec_sound_t *s, size_t frames, uint32_t rate) {
    return rate == s->rate ? frames : (size_t)((uint64_t)frames * s->rate / rate) + 2u;
}

size_t rs_rec_sound_convert(rs_rec_sound_t *s, const uint8_t *pcm, size_t frames, uint32_t channels, uint32_t rate,
                            uint8_t *out) {
    size_t n = 0u;
    if (rate != s->src_rate) {
        s->src_rate = rate;
        s->frac = 0u;
        s->prev[0] = s->prev[1] = 0;
    }
    for (size_t i = 0u; i < frames; ++i, pcm += channels * 2u) {
        int16_t cur[2] = { (int16_t)rs_get_u16_le(pcm), (int16_t)rs_get_u16_le(pcm + (channels - 1u) * 2u) };
        /* `frac` is how far past `prev` the next output lies, in 1/s->rate of an input frame */
        for (; rate != s->rate && s->frac < s->rate; s->frac += rate, ++n) {
            for (size_t c = 0u; c < 2u; ++c) {
                int64_t v = s->prev[c] + ((int64_t)cur[c] - s->prev[c]) * (int64_t)s->frac / (int64_t)s->rate;
                rs_put_u16_le(out + n * 4u + c * 2u, (uint16_t)(int16_t)v);
            }
        }
        if (rate == s->rate) {
            rs_put_u16_le(out + n * 4u, (uint16_t)cur[0]);
            rs_put_u16_le(out + n * 4u + 2u, (uint16_t)cur[1]);
            ++n;
        } else {
            s->frac -= s->rate;
        }
        s->prev[0] = cur[0];
        s->prev[1] = cur[1];
    }
    s->written += n;
    return n;
}
