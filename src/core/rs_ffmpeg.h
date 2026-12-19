/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_FFMPEG_H
#define RUBRASPICE_FFMPEG_H

/* JPEG images and video streams on Linux through the system's FFmpeg (D19): libavcodec,
 * libavutil and libswscale are opened at run time by versioned soname; nothing is linked at
 * build time and no FFmpeg header is used. Only majors checked by the pixel test are accepted
 * (libavcodec 61, libavutil 59, libswscale 8); any other counts as missing. Never built for
 * Windows, which decodes with WIC and Media Foundation. */

#include "proven.h"
#include "rs_display.h"

#include <stddef.h>
#include <stdint.h>

typedef struct rs_ffmpeg rs_ffmpeg_t;

/* Loads FFmpeg; nullptr when it is missing or of a major not accepted, with the reason in `why`
 * (may be nullptr). */
rs_ffmpeg_t *rs_ffmpeg_open(char *why, size_t why_cap);
void rs_ffmpeg_close(rs_ffmpeg_t *ff);

/* RS_VIDEO_BIT mask of the stream codecs it can decode (MJPEG, H.264, VP8, VP9, HEVC). */
uint32_t rs_ffmpeg_video_mask(const rs_ffmpeg_t *ff);
/* "libavcodec 61.19.101" */
const char *rs_ffmpeg_version_text(const rs_ffmpeg_t *ff);

/* Points the display's JPEG and video callbacks at `ff` (which must outlive the display). */
void rs_ffmpeg_attach(rs_ffmpeg_t *ff, rs_display_state_t *disp);

/* The callbacks themselves (ctx = the rs_ffmpeg_t), for tests: decode into w x h BGRA. */
proven_err_t rs_ffmpeg_decode_jpeg(void *ctx, proven_mem_view_t jpeg, uint32_t w, uint32_t h,
                                   uint8_t *out_bgra, size_t out_size);
proven_err_t rs_ffmpeg_decode_video(void *ctx, uint32_t stream_id, uint32_t codec_type, proven_mem_view_t frame,
                                    uint32_t w, uint32_t h, uint8_t *out_bgra, size_t out_size);
void rs_ffmpeg_stream_destroy(void *ctx, uint32_t stream_id);
void rs_ffmpeg_stream_destroy_all(void *ctx);

#endif /* RUBRASPICE_FFMPEG_H */
