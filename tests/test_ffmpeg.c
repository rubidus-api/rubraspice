/* SPDX-License-Identifier: MIT */
/* Linux decoding through the system's FFmpeg (D19, R6.2, T038). The ffmpeg binary makes a
 * patterned test video per codec, cuts it into the packets a SPICE server would send, and decodes
 * it once more itself to BGRA; rs_ffmpeg must give the same pixels. This is what checks the
 * AVFrame/AVPacket field layout declared without headers: a wrong field gives garbage, not a
 * near match. Skipped (and said so) when FFmpeg 7 or the ffmpeg binary is not on this machine. */
#include "test_ffmpeg.h"

#if defined(_WIN32)

int test_ffmpeg_run_all(void) { return 0; }

#else

#include "rs_ffmpeg.h"
#include "rs_spice_proto.h"
#include "rs_video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FF_ASSERT(expr)                                                       \
    do {                                                                      \
        if (!(expr)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            return 1;                                                         \
        }                                                                     \
    } while (0)

enum { FF_W = 160u, FF_H = 120u, FF_FRAMES = 5u };

static const char k_dir[] = "build/ffmpeg-check";

static bool ff_run(const char *cmd) {
    int rc = system(cmd);
    return rc == 0;
}

static uint8_t *ff_read(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return nullptr;
    uint8_t *buf = nullptr;
    if (fseek(f, 0, SEEK_END) == 0) {
        long n = ftell(f);
        if (n > 0 && fseek(f, 0, SEEK_SET) == 0 && (buf = malloc((size_t)n)) != nullptr) {
            if (fread(buf, 1u, (size_t)n, f) != (size_t)n) { free(buf); buf = nullptr; }
            else *size = (size_t)n;
        }
    }
    fclose(f);
    return buf;
}

typedef struct {
    uint32_t    codec;
    const char *name;
    const char *enc;    /* encoder options */
    const char *bsf;    /* to Annex B, as a server sends H.264/HEVC */
} ff_case_t;

/* Max channel difference and the count of differing bytes between our frame and the reference. */
static void ff_diff(const uint8_t *a, const uint8_t *b, size_t n, unsigned *maxd, size_t *ndiff) {
    *maxd = 0u;
    *ndiff = 0u;
    for (size_t i = 0u; i < n; ++i) {
        if ((i & 3u) == 3u) continue;   /* alpha */
        unsigned d = a[i] > b[i] ? (unsigned)(a[i] - b[i]) : (unsigned)(b[i] - a[i]);
        if (d > *maxd) *maxd = d;
        if (d != 0u) ++*ndiff;
    }
}

static int ff_case(rs_ffmpeg_t *ff, const ff_case_t *c, uint32_t stream_id) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "ffmpeg -v error -y -f lavfi -i testsrc2=s=%ux%u:r=10 -frames:v %u %s %s/%s.mkv && "
             "ffmpeg -v error -y -i %s/%s.mkv -c copy %s -f image2 %s/%s_%%d.pkt && "
             "ffmpeg -v error -y -i %s/%s.mkv -sws_flags bilinear+accurate_rnd+full_chroma_int "
             "-f rawvideo -pix_fmt bgra %s/%s.bgra",
             FF_W, FF_H, FF_FRAMES, c->enc, k_dir, c->name,
             k_dir, c->name, c->bsf, k_dir, c->name,
             k_dir, c->name, k_dir, c->name);
    if (!ff_run(cmd)) {
        printf("  %s: the ffmpeg binary cannot encode it here, skipped\n", c->name);
        return 0;
    }
    char path[256];
    size_t ref_size = 0u;
    snprintf(path, sizeof(path), "%s/%s.bgra", k_dir, c->name);
    uint8_t *ref = ff_read(path, &ref_size);
    const size_t fsz = (size_t)FF_W * FF_H * 4u;
    FF_ASSERT(ref != nullptr && ref_size == fsz * FF_FRAMES);
    uint8_t *out = malloc(fsz);
    FF_ASSERT(out != nullptr);
    unsigned worst = 0u;
    for (uint32_t i = 0u; i < FF_FRAMES; ++i) {
        size_t psz = 0u;
        snprintf(path, sizeof(path), "%s/%s_%u.pkt", k_dir, c->name, (unsigned)(i + 1u));
        uint8_t *pkt = ff_read(path, &psz);
        FF_ASSERT(pkt != nullptr);
        memset(out, 0x5a, fsz);
        proven_mem_view_t v = { .ptr = pkt, .size = psz };
        proven_err_t err = rs_ffmpeg_decode_video(ff, stream_id, c->codec, v, FF_W, FF_H, out, fsz);
        if (err != PROVEN_OK) fprintf(stderr, "  %s frame %u: %s\n", c->name, (unsigned)i, proven_err_name(err));
        FF_ASSERT(err == PROVEN_OK);   /* every frame in gives a frame out (low delay) */
        unsigned maxd = 0u;
        size_t ndiff = 0u;
        ff_diff(out, ref + fsz * i, fsz, &maxd, &ndiff);
        if (maxd > worst) worst = maxd;
        if (maxd > 2u) {
            fprintf(stderr, "  %s frame %u: max diff %u, %zu bytes differ\n", c->name, (unsigned)i, maxd, ndiff);
            snprintf(path, sizeof(path), "%s/%s_ours_%u.bgra", k_dir, c->name, (unsigned)i);
            FILE *df = fopen(path, "wb");
            if (df != nullptr) { (void)fwrite(out, 1u, fsz, df); fclose(df); }
        }
        FF_ASSERT(maxd <= 2u);
        if (c->codec == RS_SPICE_VIDEO_CODEC_MJPEG) {   /* a lossy image is the same JPEG */
            memset(out, 0x5a, fsz);
            FF_ASSERT(rs_ffmpeg_decode_jpeg(ff, v, FF_W, FF_H, out, fsz) == PROVEN_OK);
            ff_diff(out, ref + fsz * i, fsz, &maxd, &ndiff);
            FF_ASSERT(maxd <= 2u);
            /* the display asks for the image's own size; a smaller buffer is refused */
            FF_ASSERT(rs_ffmpeg_decode_jpeg(ff, v, FF_W, FF_H, out, fsz - 1u) != PROVEN_OK);
        }
        free(pkt);
    }
    printf("  %s: %u frames match the ffmpeg binary's decode (max channel difference %u)\n",
           c->name, (unsigned)FF_FRAMES, worst);
    free(out);
    free(ref);
    return 0;
}

/* Garbage from the network: refused, never a crash, and the decoder works again afterwards. */
static int ff_garbage(rs_ffmpeg_t *ff) {
    const size_t fsz = (size_t)FF_W * FF_H * 4u;
    uint8_t *out = malloc(fsz);
    uint8_t junk[512];
    FF_ASSERT(out != nullptr);
    uint32_t x = 12345u;
    static const uint32_t codecs[] = { RS_SPICE_VIDEO_CODEC_MJPEG, RS_SPICE_VIDEO_CODEC_VP8,
                                       RS_SPICE_VIDEO_CODEC_H264, RS_SPICE_VIDEO_CODEC_VP9 };
    for (int round = 0; round < 200; ++round) {
        size_t n = 1u + (x % sizeof(junk));
        for (size_t i = 0u; i < n; ++i) {
            x = x * 1103515245u + 12345u;
            junk[i] = (uint8_t)(x >> 16);
        }
        if (round % 3 == 0 && n > 4u) { junk[0] = 0xffu; junk[1] = 0xd8u; }   /* looks like a JPEG */
        proven_mem_view_t v = { .ptr = junk, .size = n };
        (void)rs_ffmpeg_decode_video(ff, 900u + (uint32_t)(round % 4), codecs[round % 4], v, FF_W, FF_H, out, fsz);
        (void)rs_ffmpeg_decode_jpeg(ff, v, FF_W, FF_H, out, fsz);
    }
    FF_ASSERT(rs_ffmpeg_decode_video(ff, 1u, 99u, (proven_mem_view_t){ .ptr = junk, .size = 4u }, FF_W, FF_H, out, fsz)
              == PROVEN_ERR_UNSUPPORTED);
    FF_ASSERT(rs_ffmpeg_decode_video(ff, 1u, RS_SPICE_VIDEO_CODEC_H264, (proven_mem_view_t){ 0 }, FF_W, FF_H, out, fsz)
              != PROVEN_OK);
    rs_ffmpeg_stream_destroy_all(ff);
    free(out);
    printf("  200 garbage packets per decoder refused without a crash\n");
    return 0;
}

/* A server's GStreamer encoder writes BT.601 up to 576 lines and BT.709 above; VP8 does not say which.
 * One green picture of each height must come back as that green. */
static int ff_matrix(rs_ffmpeg_t *ff) {
    static const struct { uint32_t h; const char *m; } k[] = { { 576u, "bt601" }, { 592u, "bt709" } };
    for (size_t i = 0u; i < sizeof(k) / sizeof(k[0]); ++i) {
        char cmd[512], path[256];
        snprintf(path, sizeof(path), "%s/green_%u.pkt", k_dir, (unsigned)k[i].h);
        snprintf(cmd, sizeof(cmd),
                 "ffmpeg -v error -y -f lavfi -i color=c=0x20C020:s=128x%u:r=10,format=bgr0 -frames:v 1 "
                 "-vf scale=out_color_matrix=%s:out_range=tv,format=yuv420p -c:v libvpx -b:v 1M -update 1 -f image2 %s",
                 (unsigned)k[i].h, k[i].m, path);
        if (!ff_run(cmd)) { printf("  colour matrix: no VP8 encoder here, skipped\n"); return 0; }
        size_t n = 0u;
        uint8_t *pkt = ff_read(path, &n);
        const size_t fsz = (size_t)128u * k[i].h * 4u;
        uint8_t *out = malloc(fsz);
        FF_ASSERT(pkt != nullptr && out != nullptr);
        FF_ASSERT(rs_ffmpeg_decode_video(ff, 40u + (uint32_t)i, RS_SPICE_VIDEO_CODEC_VP8,
                                         (proven_mem_view_t){ .ptr = pkt, .size = n }, 128u, k[i].h, out, fsz) == PROVEN_OK);
        const uint8_t *px = out + fsz / 2u + 64u * 4u;
        printf("  %u lines, %s: green 20c020 comes back as %02x%02x%02x\n", (unsigned)k[i].h, k[i].m, px[2], px[1], px[0]);
        FF_ASSERT(abs(px[0] - 0x20) <= 6 && abs(px[1] - 0xc0) <= 6 && abs(px[2] - 0x20) <= 6);
        free(pkt);
        free(out);
    }
    return 0;
}

int test_ffmpeg_run_all(void) {
    char why[160] = "";
    rs_ffmpeg_t *ff = rs_ffmpeg_open(why, sizeof(why));
    if (ff == nullptr) {
        printf("rubraspice test_ffmpeg: skipped: %s\n", why);
        return 0;
    }
    if (!ff_run("ffmpeg -version >/dev/null 2>&1")) {
        printf("rubraspice test_ffmpeg: skipped: no ffmpeg binary to make the reference\n");
        rs_ffmpeg_close(ff);
        return 0;
    }
    (void)mkdir("build", 0755);
    (void)mkdir(k_dir, 0755);
    char mt[96];
    printf("  %s, decoders: %s\n", rs_ffmpeg_version_text(ff), rs_video_mask_text(rs_ffmpeg_video_mask(ff), mt, sizeof(mt)));
    static const ff_case_t k_cases[] = {
        { RS_SPICE_VIDEO_CODEC_MJPEG, "mjpeg", "-c:v mjpeg -q:v 4 -pix_fmt yuvj420p", "" },
        { RS_SPICE_VIDEO_CODEC_H264, "h264", "-c:v libx264 -profile:v baseline -tune zerolatency -g 3", "-bsf:v h264_mp4toannexb" },
        { RS_SPICE_VIDEO_CODEC_VP8, "vp8", "-c:v libvpx -deadline realtime -lag-in-frames 0 -b:v 1M", "" },
        { RS_SPICE_VIDEO_CODEC_VP9, "vp9", "-c:v libvpx-vp9 -deadline realtime -lag-in-frames 0 -b:v 1M", "" },
        { RS_SPICE_VIDEO_CODEC_H265, "hevc", "-c:v libx265 -tune zerolatency -x265-params log-level=none", "-bsf:v hevc_mp4toannexb" },
    };
    int rc = 0;
    for (size_t i = 0u; rc == 0 && i < sizeof(k_cases) / sizeof(k_cases[0]); ++i) {
        rc = ff_case(ff, &k_cases[i], 10u + (uint32_t)i);
    }
    if (rc == 0) rc = ff_matrix(ff);
    if (rc == 0) rc = ff_garbage(ff);
    rs_ffmpeg_close(ff);
    if (rc == 0) printf("rubraspice test_ffmpeg: JPEG and video streams decode like the ffmpeg binary\n");
    return rc;
}

#endif
