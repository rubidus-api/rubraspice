/* SPDX-License-Identifier: MIT */
/* FFmpeg through dlopen (D19). See rs_ffmpeg.h. Without headers, this file declares only what it
 * touches, written from FFmpeg 7.1's public headers (libavcodec 61, libavutil 59, libswscale 8):
 * the functions below, and the leading fields of AVFrame and AVPacket, which have kept this
 * order since FFmpeg 1.x. Codecs are found by name and pixel formats by av_get_pix_fmt(), so no
 * enum value is copied either. tests/test_ffmpeg.c compares decoded pixels with the ffmpeg
 * binary's own decode; a major is accepted only after that test passes on it. */

#if defined(_WIN32)

typedef int rs_ffmpeg_not_on_windows_t;

#else

#include "rs_ffmpeg.h"

#include "rs_spice_proto.h"
#include "rs_video.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RS_FF_AVCODEC_MAJOR = 61,
    RS_FF_AVUTIL_MAJOR = 59,
    RS_FF_SWSCALE_MAJOR = 8,
    RS_FF_MAX_STREAMS = RS_DISPLAY_MAX_STREAMS,
    RS_FF_MAX_PIXELS = 32 * 1024 * 1024,   /* twice the largest surface (64 MiB): room for alignment */
    RS_FF_EAGAIN = -11,          /* AVERROR(EAGAIN) on Linux */
    RS_FF_SWS_BILINEAR = 2,
    RS_FF_SWS_ACCURATE_RND = 0x40000,
    RS_FF_SWS_FULL_CHR_H_INT = 0x2000,
    RS_FF_SWS_CS_ITU709 = 1,
    RS_FF_LOG_QUIET = -8,
};

/* AVFrame, leading fields (libavutil/frame.h). */
typedef struct {
    uint8_t  *data[8];
    int       linesize[8];
    uint8_t **extended_data;
    int       width;
    int       height;
    int       nb_samples;
    int       format;
} rs_av_frame_head_t;

/* AVPacket, leading fields (libavcodec/packet.h). */
typedef struct {
    void    *buf;
    int64_t  pts;
    int64_t  dts;
    uint8_t *data;
    int      size;
    int      stream_index;
    int      flags;
} rs_av_packet_head_t;

typedef struct {
    bool     used;
    uint32_t stream_id;
    uint32_t codec_type;
    void    *ctx;          /* AVCodecContext */
} rs_ff_stream_t;

struct rs_ffmpeg {
    void *h_util, *h_codec, *h_sws;
    unsigned (*avcodec_version)(void);
    unsigned (*avutil_version)(void);
    unsigned (*swscale_version)(void);
    const void *(*avcodec_find_decoder_by_name)(const char *name);
    void *(*avcodec_alloc_context3)(const void *codec);
    int (*avcodec_open2)(void *ctx, const void *codec, void **options);
    int (*avcodec_send_packet)(void *ctx, const void *pkt);
    int (*avcodec_receive_frame)(void *ctx, void *frame);
    void (*avcodec_free_context)(void **ctx);
    void *(*av_packet_alloc)(void);
    void (*av_packet_free)(void **pkt);
    void (*av_packet_unref)(void *pkt);
    void *(*av_frame_alloc)(void);
    void (*av_frame_free)(void **frame);
    void (*av_frame_unref)(void *frame);
    int (*av_get_pix_fmt)(const char *name);
    void (*av_log_set_level)(int level);
    int (*av_opt_set_int)(void *obj, const char *name, int64_t val, int flags);
    int (*av_opt_set)(void *obj, const char *name, const char *val, int flags);
    void *(*sws_getContext)(int sw, int sh, int sfmt, int dw, int dh, int dfmt, int flags,
                            void *sf, void *df, const double *param);
    int (*sws_scale)(void *ctx, const uint8_t *const src[], const int sstride[], int y, int h,
                     uint8_t *const dst[], const int dstride[]);
    void (*sws_freeContext)(void *ctx);
    const int *(*sws_getCoefficients)(int colorspace);
    int (*sws_getColorspaceDetails)(void *ctx, int **inv_table, int *src_range, int **table, int *dst_range,
                                    int *brightness, int *contrast, int *saturation);
    int (*sws_setColorspaceDetails)(void *ctx, const int inv_table[4], int src_range, const int table[4], int dst_range,
                                    int brightness, int contrast, int saturation);

    const void *dec[RS_VIDEO_CODEC_SLOTS];   /* by RS_SPICE_VIDEO_CODEC_* */
    int         fmt_bgra;
    void       *pkt;
    void       *frame;
    void       *sws;
    int         sws_key[6];    /* src w, h, format, dst w, h, BT.709 of `sws` */
    void       *jpeg_ctx;
    rs_ff_stream_t streams[RS_FF_MAX_STREAMS];
    char        version[48];
};

static bool rs_ff_sym(void *h, const char *name, void *out_fn) {
    void *p = dlsym(h, name);
    if (p == nullptr) return false;
    memcpy(out_fn, &p, sizeof(p));
    return true;
}

static void rs_ff_why(char *why, size_t cap, const char *msg) {
    if (why != nullptr && cap > 0u) snprintf(why, cap, "%s", msg);
}

rs_ffmpeg_t *rs_ffmpeg_open(char *why, size_t why_cap) {
    rs_ffmpeg_t *ff = calloc(1u, sizeof(*ff));
    if (ff == nullptr) return nullptr;
    ff->h_util = dlopen("libavutil.so.59", RTLD_NOW | RTLD_LOCAL);
    ff->h_codec = ff->h_util != nullptr ? dlopen("libavcodec.so.61", RTLD_NOW | RTLD_LOCAL) : nullptr;
    ff->h_sws = ff->h_codec != nullptr ? dlopen("libswscale.so.8", RTLD_NOW | RTLD_LOCAL) : nullptr;
    if (ff->h_sws == nullptr) {
        rs_ff_why(why, why_cap, "FFmpeg 7 (libavcodec.so.61, libavutil.so.59, libswscale.so.8) is not installed");
        rs_ffmpeg_close(ff);
        return nullptr;
    }
    bool ok =
        rs_ff_sym(ff->h_codec, "avcodec_version", &ff->avcodec_version) &&
        rs_ff_sym(ff->h_util, "avutil_version", &ff->avutil_version) &&
        rs_ff_sym(ff->h_sws, "swscale_version", &ff->swscale_version) &&
        rs_ff_sym(ff->h_codec, "avcodec_find_decoder_by_name", &ff->avcodec_find_decoder_by_name) &&
        rs_ff_sym(ff->h_codec, "avcodec_alloc_context3", &ff->avcodec_alloc_context3) &&
        rs_ff_sym(ff->h_codec, "avcodec_open2", &ff->avcodec_open2) &&
        rs_ff_sym(ff->h_codec, "avcodec_send_packet", &ff->avcodec_send_packet) &&
        rs_ff_sym(ff->h_codec, "avcodec_receive_frame", &ff->avcodec_receive_frame) &&
        rs_ff_sym(ff->h_codec, "avcodec_free_context", &ff->avcodec_free_context) &&
        rs_ff_sym(ff->h_codec, "av_packet_alloc", &ff->av_packet_alloc) &&
        rs_ff_sym(ff->h_codec, "av_packet_free", &ff->av_packet_free) &&
        rs_ff_sym(ff->h_codec, "av_packet_unref", &ff->av_packet_unref) &&
        rs_ff_sym(ff->h_util, "av_frame_alloc", &ff->av_frame_alloc) &&
        rs_ff_sym(ff->h_util, "av_frame_free", &ff->av_frame_free) &&
        rs_ff_sym(ff->h_util, "av_frame_unref", &ff->av_frame_unref) &&
        rs_ff_sym(ff->h_util, "av_get_pix_fmt", &ff->av_get_pix_fmt) &&
        rs_ff_sym(ff->h_util, "av_log_set_level", &ff->av_log_set_level) &&
        rs_ff_sym(ff->h_util, "av_opt_set_int", &ff->av_opt_set_int) &&
        rs_ff_sym(ff->h_util, "av_opt_set", &ff->av_opt_set) &&
        rs_ff_sym(ff->h_sws, "sws_getContext", &ff->sws_getContext) &&
        rs_ff_sym(ff->h_sws, "sws_scale", &ff->sws_scale) &&
        rs_ff_sym(ff->h_sws, "sws_freeContext", &ff->sws_freeContext) &&
        rs_ff_sym(ff->h_sws, "sws_getCoefficients", &ff->sws_getCoefficients) &&
        rs_ff_sym(ff->h_sws, "sws_getColorspaceDetails", &ff->sws_getColorspaceDetails) &&
        rs_ff_sym(ff->h_sws, "sws_setColorspaceDetails", &ff->sws_setColorspaceDetails);
    if (!ok) {
        rs_ff_why(why, why_cap, "FFmpeg lacks a function the runner needs");
        rs_ffmpeg_close(ff);
        return nullptr;
    }
    unsigned vc = ff->avcodec_version(), vu = ff->avutil_version(), vs = ff->swscale_version();
    if ((vc >> 16) != RS_FF_AVCODEC_MAJOR || (vu >> 16) != RS_FF_AVUTIL_MAJOR || (vs >> 16) != RS_FF_SWSCALE_MAJOR) {
        rs_ff_why(why, why_cap, "FFmpeg major version not tested with this build");
        rs_ffmpeg_close(ff);
        return nullptr;
    }
    snprintf(ff->version, sizeof(ff->version), "libavcodec %u.%u.%u", vc >> 16, (vc >> 8) & 0xffu, vc & 0xffu);
    ff->av_log_set_level(RS_FF_LOG_QUIET);   /* network data must not flood the runner's stderr */
    ff->fmt_bgra = ff->av_get_pix_fmt("bgra");
    ff->pkt = ff->av_packet_alloc();
    ff->frame = ff->av_frame_alloc();
    if (ff->fmt_bgra < 0 || ff->pkt == nullptr || ff->frame == nullptr) {
        rs_ff_why(why, why_cap, "FFmpeg could not be set up");
        rs_ffmpeg_close(ff);
        return nullptr;
    }
    static const struct { uint32_t codec; const char *name; } k_dec[] = {
        { RS_SPICE_VIDEO_CODEC_MJPEG, "mjpeg" }, { RS_SPICE_VIDEO_CODEC_VP8, "vp8" },
        { RS_SPICE_VIDEO_CODEC_H264, "h264" }, { RS_SPICE_VIDEO_CODEC_VP9, "vp9" },
        { RS_SPICE_VIDEO_CODEC_H265, "hevc" },
    };
    for (size_t i = 0u; i < sizeof(k_dec) / sizeof(k_dec[0]); ++i) {
        ff->dec[k_dec[i].codec] = ff->avcodec_find_decoder_by_name(k_dec[i].name);
    }
    if (ff->dec[RS_SPICE_VIDEO_CODEC_MJPEG] == nullptr) {
        rs_ff_why(why, why_cap, "FFmpeg has no MJPEG decoder");
        rs_ffmpeg_close(ff);
        return nullptr;
    }
    return ff;
}

static void rs_ff_free_ctx(rs_ffmpeg_t *ff, void **ctx) {
    if (*ctx != nullptr) ff->avcodec_free_context(ctx);
    *ctx = nullptr;
}

void rs_ffmpeg_stream_destroy_all(void *vctx) {
    rs_ffmpeg_t *ff = (rs_ffmpeg_t *)vctx;
    if (ff == nullptr || ff->avcodec_free_context == nullptr) return;
    for (size_t i = 0u; i < RS_FF_MAX_STREAMS; ++i) {
        rs_ff_free_ctx(ff, &ff->streams[i].ctx);
        ff->streams[i] = (rs_ff_stream_t){ 0 };
    }
}

void rs_ffmpeg_stream_destroy(void *vctx, uint32_t stream_id) {
    rs_ffmpeg_t *ff = (rs_ffmpeg_t *)vctx;
    if (ff == nullptr) return;
    for (size_t i = 0u; i < RS_FF_MAX_STREAMS; ++i) {
        if (ff->streams[i].used && ff->streams[i].stream_id == stream_id) {
            rs_ff_free_ctx(ff, &ff->streams[i].ctx);
            ff->streams[i] = (rs_ff_stream_t){ 0 };
        }
    }
}

void rs_ffmpeg_close(rs_ffmpeg_t *ff) {
    if (ff == nullptr) return;
    rs_ffmpeg_stream_destroy_all(ff);
    if (ff->jpeg_ctx != nullptr) rs_ff_free_ctx(ff, &ff->jpeg_ctx);
    if (ff->sws != nullptr) ff->sws_freeContext(ff->sws);
    if (ff->frame != nullptr) ff->av_frame_free(&ff->frame);
    if (ff->pkt != nullptr) ff->av_packet_free(&ff->pkt);
    /* The libraries stay loaded until the process ends: FFmpeg's codec libraries set up global
     * state once (and some are not safe to unload), so a dlclose would only lose that state. A
     * second rs_ffmpeg_open gets the same handles from the loader. */
    free(ff);
}

uint32_t rs_ffmpeg_video_mask(const rs_ffmpeg_t *ff) {
    uint32_t m = 0u;
    if (ff == nullptr) return 0u;
    for (uint32_t c = 1u; c < RS_VIDEO_CODEC_SLOTS; ++c) {
        if (ff->dec[c] != nullptr) m |= RS_VIDEO_BIT(c);
    }
    return m;
}

const char *rs_ffmpeg_version_text(const rs_ffmpeg_t *ff) {
    return ff != nullptr ? ff->version : "";
}

void rs_ffmpeg_attach(rs_ffmpeg_t *ff, rs_display_state_t *disp) {
    if (ff == nullptr || disp == nullptr) return;
    disp->decode_jpeg_fn = rs_ffmpeg_decode_jpeg;
    disp->decode_video_fn = rs_ffmpeg_decode_video;
    disp->stream_destroy_fn = rs_ffmpeg_stream_destroy;
    disp->stream_destroy_all_fn = rs_ffmpeg_stream_destroy_all;
    disp->cb_ctx = ff;
}

static void *rs_ff_new_ctx(rs_ffmpeg_t *ff, uint32_t codec) {
    const void *dec = codec < RS_VIDEO_CODEC_SLOTS ? ff->dec[codec] : nullptr;
    if (dec == nullptr) return nullptr;
    void *ctx = ff->avcodec_alloc_context3(dec);
    if (ctx == nullptr) return nullptr;
    (void)ff->av_opt_set_int(ctx, "threads", 1, 0);         /* frame threads would hold frames back */
    (void)ff->av_opt_set_int(ctx, "max_pixels", RS_FF_MAX_PIXELS, 0);   /* the bitstream names its own size */
    (void)ff->av_opt_set(ctx, "flags", "+low_delay", 0);    /* a frame out for every frame in */
    if (ff->avcodec_open2(ctx, dec, nullptr) < 0) {
        ff->avcodec_free_context(&ctx);
        return nullptr;
    }
    return ctx;
}

/* swscale takes BT.601 unless told otherwise. The range stays as it found it. */
static bool rs_ff_set_bt709(rs_ffmpeg_t *ff) {
    int *inv = nullptr, *tab = nullptr, sr = 0, dr = 0, br = 0, co = 0, sa = 0;
    return ff->sws_getColorspaceDetails(ff->sws, &inv, &sr, &tab, &dr, &br, &co, &sa) >= 0 &&
           ff->sws_setColorspaceDetails(ff->sws, ff->sws_getCoefficients(RS_FF_SWS_CS_ITU709), sr, tab, dr, br, co, sa) >= 0;
}

/* Sends one packet, takes the newest frame it gives and converts it to w x h BGRA. */
static proven_err_t rs_ff_decode(rs_ffmpeg_t *ff, void *ctx, proven_mem_view_t data, bool bt709,
                                 uint32_t w, uint32_t h, uint8_t *out, size_t out_size) {
    if (data.ptr == nullptr || data.size == 0u || data.size > (size_t)INT32_MAX) return PROVEN_ERR_INVALID_FORMAT;
    if (w == 0u || h == 0u || w > 16384u || h > 16384u || out == nullptr || out_size < (size_t)w * h * 4u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    rs_av_packet_head_t *pkt = (rs_av_packet_head_t *)ff->pkt;
    ff->av_packet_unref(ff->pkt);
    pkt->data = (uint8_t *)data.ptr;   /* not refcounted: libavcodec copies it */
    pkt->size = (int)data.size;
    int rc = ff->avcodec_send_packet(ctx, ff->pkt);
    pkt->data = nullptr;
    pkt->size = 0;
    if (rc < 0) return PROVEN_ERR_INVALID_FORMAT;
    bool got = false;
    proven_err_t err = PROVEN_OK;
    for (;;) {
        ff->av_frame_unref(ff->frame);
        rc = ff->avcodec_receive_frame(ctx, ff->frame);
        if (rc == RS_FF_EAGAIN) break;
        if (rc < 0) { err = got ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT; break; }
        const rs_av_frame_head_t *f = (const rs_av_frame_head_t *)ff->frame;
        if (f->width <= 0 || f->height <= 0 || f->width > 16384 || f->height > 16384 || f->format < 0 ||
            f->data[0] == nullptr) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        /* Our own key, not sws_getCachedContext: that one takes yuvj420p (full range, MJPEG)
         * and yuv420p (TV range, H.264) for the same and keeps the wrong range. */
        int key[6] = { f->width, f->height, f->format, (int)w, (int)h, bt709 ? 1 : 0 };
        if (ff->sws == nullptr || memcmp(key, ff->sws_key, sizeof(key)) != 0) {
            if (ff->sws != nullptr) ff->sws_freeContext(ff->sws);
            ff->sws = ff->sws_getContext(f->width, f->height, f->format, (int)w, (int)h, ff->fmt_bgra,
                                         RS_FF_SWS_BILINEAR | RS_FF_SWS_ACCURATE_RND | RS_FF_SWS_FULL_CHR_H_INT,
                                         nullptr, nullptr, nullptr);
            if (ff->sws != nullptr && bt709 && !rs_ff_set_bt709(ff)) {
                ff->sws_freeContext(ff->sws);
                ff->sws = nullptr;
            }
            memcpy(ff->sws_key, key, sizeof(key));
        }
        if (ff->sws == nullptr) { err = PROVEN_ERR_UNSUPPORTED; break; }
        uint8_t *dst[4] = { out, nullptr, nullptr, nullptr };
        int dst_stride[4] = { (int)w * 4, 0, 0, 0 };
        if (ff->sws_scale(ff->sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, dst_stride) != (int)h) {
            err = PROVEN_ERR_INVALID_FORMAT;
            break;
        }
        got = true;
    }
    ff->av_frame_unref(ff->frame);
    if (!proven_is_ok(err)) return err;
    return got ? PROVEN_OK : PROVEN_ERR_AGAIN;
}

proven_err_t rs_ffmpeg_decode_jpeg(void *vctx, proven_mem_view_t jpeg, uint32_t w, uint32_t h,
                                   uint8_t *out_bgra, size_t out_size) {
    rs_ffmpeg_t *ff = (rs_ffmpeg_t *)vctx;
    if (ff == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (ff->jpeg_ctx == nullptr && (ff->jpeg_ctx = rs_ff_new_ctx(ff, RS_SPICE_VIDEO_CODEC_MJPEG)) == nullptr) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    proven_err_t err = rs_ff_decode(ff, ff->jpeg_ctx, jpeg, false, w, h, out_bgra, out_size);
    if (!proven_is_ok(err)) rs_ff_free_ctx(ff, &ff->jpeg_ctx);   /* start clean after a bad image */
    return err == PROVEN_ERR_AGAIN ? PROVEN_ERR_INVALID_FORMAT : err;
}

proven_err_t rs_ffmpeg_decode_video(void *vctx, uint32_t stream_id, uint32_t codec_type, proven_mem_view_t frame,
                                    uint32_t w, uint32_t h, uint8_t *out_bgra, size_t out_size) {
    rs_ffmpeg_t *ff = (rs_ffmpeg_t *)vctx;
    if (ff == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (codec_type >= RS_VIDEO_CODEC_SLOTS || ff->dec[codec_type] == nullptr) return PROVEN_ERR_UNSUPPORTED;
    rs_ff_stream_t *slot = nullptr, *free_slot = nullptr;
    for (size_t i = 0u; i < RS_FF_MAX_STREAMS; ++i) {
        if (ff->streams[i].used && ff->streams[i].stream_id == stream_id) slot = &ff->streams[i];
        else if (!ff->streams[i].used && free_slot == nullptr) free_slot = &ff->streams[i];
    }
    if (slot != nullptr && slot->codec_type != codec_type) {
        rs_ff_free_ctx(ff, &slot->ctx);
        *slot = (rs_ff_stream_t){ 0 };
        free_slot = slot;
        slot = nullptr;
    }
    if (slot == nullptr) {
        if (free_slot == nullptr) return PROVEN_ERR_OUT_OF_BOUNDS;
        void *ctx = rs_ff_new_ctx(ff, codec_type);
        if (ctx == nullptr) return PROVEN_ERR_UNSUPPORTED;
        *free_slot = (rs_ff_stream_t){ .used = true, .stream_id = stream_id, .codec_type = codec_type, .ctx = ctx };
        slot = free_slot;
    }
    bool bt709 = codec_type != RS_SPICE_VIDEO_CODEC_MJPEG && rs_video_is_bt709(h);
    return rs_ff_decode(ff, slot->ctx, frame, bt709, w, h, out_bgra, out_size);
}

#endif /* !_WIN32 */
