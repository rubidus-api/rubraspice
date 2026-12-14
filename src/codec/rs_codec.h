/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CODEC_H
#define RUBRASPICE_CODEC_H

/**
 * @brief SPICE image and video stream codec identifiers.
 */
typedef enum {
    RS_CODEC_RAW = 0,
    RS_CODEC_QUIC,
    RS_CODEC_LZ,
    RS_CODEC_GLZ,
    RS_CODEC_JPEG,
    RS_CODEC_MJPEG,
    RS_CODEC_LZ4,
    RS_CODEC_H264,
    RS_CODEC_VP8,
    RS_CODEC_VP9,
    RS_CODEC_H265,
} rs_codec_id_t;

/**
 * @brief Decoder backend selection for a SPICE surface or video stream.
 *
 * Windows built-in codecs (WIC and Media Foundation) are preferred whenever
 * available; optional FFmpeg dynamic loading is reserved strictly as a
 * last-resort fallback if a required stream codec cannot be decoded natively.
 */
typedef enum {
    RS_CODEC_BACKEND_BUILTIN_SW = 0,
    RS_CODEC_BACKEND_WIN_WIC,
    RS_CODEC_BACKEND_WIN_MF,
    RS_CODEC_BACKEND_FFMPEG_OPT,
} rs_codec_backend_t;

/**
 * @brief Select the default decoder backend for a given SPICE codec.
 */
[[nodiscard]] rs_codec_backend_t rs_codec_preferred_backend(rs_codec_id_t codec);

#endif /* RUBRASPICE_CODEC_H */
