/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_CODEC_H
#define RUBRASPICE_WIN_CODEC_H

#ifdef _WIN32

#include "proven.h"
#include "rs_display.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct rs_win_codec_ctx rs_win_codec_ctx_t;

proven_err_t rs_win_codec_create(rs_win_codec_ctx_t **out_ctx);
void rs_win_codec_destroy(rs_win_codec_ctx_t *ctx);
void rs_win_codec_destroy_stream(void *ctx, uint32_t stream_id);
void rs_win_codec_destroy_all_streams(void *ctx);

proven_err_t rs_win_decode_jpeg(
    void *ctx,
    proven_mem_view_t jpeg_bytes,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size);

proven_err_t rs_win_decode_video(
    void *ctx,
    uint32_t stream_id,
    uint32_t codec_type,
    proven_mem_view_t frame_bytes,
    uint32_t width,
    uint32_t height,
    uint8_t *out_bgra,
    size_t out_size);

/* Codecs (bit = RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_*)) that have a Media
 * Foundation decoder on this PC, found the same way decoding finds them.
 * MJPEG is not included: it is decoded with WIC and always available.
 * Self-contained: callable from any thread, before any codec context. */
uint32_t rs_win_codec_probe_video_decoders(void);

/* After a stream opened a Media Foundation decoder for a codec for the first
 * time in this context: true, with the codec and the decoder's name (UTF-8).
 * Call from the decoding thread; each codec is reported once. */
bool rs_win_codec_take_decoder_note(void *ctx, uint8_t *out_codec, char *name, size_t name_cap);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_CODEC_H */
