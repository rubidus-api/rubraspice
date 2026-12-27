/* SPDX-License-Identifier: MIT */
#include "rs_opus.h"

#include "opus.h"

#include "proven/alloc_check.h"
#include "proven/error.h"

bool rs_opus_format_ok(uint32_t rate, uint32_t channels) {
    return (channels == 1u || channels == 2u) &&
           (rate == 8000u || rate == 12000u || rate == 16000u || rate == 24000u || rate == 48000u);
}

void rs_opus_close(rs_opus_t *o) {
    if (o == nullptr) return;
    if (o->st != nullptr) o->alloc.free_fn(o->alloc.ctx, o->st);
    *o = (rs_opus_t){ 0 };
}

static bool rs_opus_open(rs_opus_t *o, proven_allocator_t alloc, bool encoder, uint32_t rate, uint32_t channels) {
    if (o->st != nullptr && o->rate == rate && o->channels == channels) return true;
    rs_opus_close(o);
    if (!rs_opus_format_ok(rate, channels) || !proven_alloc_is_valid(alloc)) return false;
    int size = encoder ? opus_encoder_get_size((int)channels) : opus_decoder_get_size((int)channels);
    if (size <= 0) return false;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, (size_t)size, 16u);
    if (!proven_is_ok(m.err)) return false;
    int err = encoder ? opus_encoder_init((OpusEncoder *)m.value.ptr, (opus_int32)rate, (int)channels, OPUS_APPLICATION_AUDIO)
                      : opus_decoder_init((OpusDecoder *)m.value.ptr, (opus_int32)rate, (int)channels);
    if (err != OPUS_OK) {
        alloc.free_fn(alloc.ctx, m.value.ptr);
        return false;
    }
    *o = (rs_opus_t){ .alloc = alloc, .st = m.value.ptr, .rate = rate, .channels = channels };
    return true;
}

size_t rs_opus_decode(rs_opus_t *o, proven_allocator_t alloc, uint32_t rate, uint32_t channels,
                      proven_mem_view_t packet, int16_t *out) {
    /* an empty packet would mean "conceal a loss" to libopus */
    if (o == nullptr || out == nullptr || packet.ptr == nullptr || packet.size == 0u || packet.size > RS_OPUS_MAX_PACKET ||
        !rs_opus_open(o, alloc, false, rate, channels)) {
        return 0u;
    }
    int n = opus_decode((OpusDecoder *)o->st, packet.ptr, (opus_int32)packet.size, out, RS_OPUS_MAX_FRAMES, 0);
    return n > 0 ? (size_t)n : 0u;
}

uint32_t rs_opus_encode_frames(uint32_t rate) { return rate / 100u; }

size_t rs_opus_encode(rs_opus_t *o, proven_allocator_t alloc, uint32_t rate, uint32_t channels,
                      const int16_t *pcm, uint8_t *out, size_t cap) {
    if (o == nullptr || pcm == nullptr || out == nullptr || cap == 0u || !rs_opus_open(o, alloc, true, rate, channels)) {
        return 0u;
    }
    if (cap > RS_OPUS_MAX_PACKET) cap = RS_OPUS_MAX_PACKET;
    int n = opus_encode((OpusEncoder *)o->st, pcm, (int)rs_opus_encode_frames(rate), out, (opus_int32)cap);
    return n > 0 ? (size_t)n : 0u;
}
