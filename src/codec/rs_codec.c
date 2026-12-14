/* SPDX-License-Identifier: MIT */
#include "rs_codec.h"

rs_codec_backend_t rs_codec_preferred_backend(rs_codec_id_t codec) {
    switch (codec) {
    case RS_CODEC_JPEG:
    case RS_CODEC_MJPEG:
        return RS_CODEC_BACKEND_WIN_WIC;
    case RS_CODEC_H264:
    case RS_CODEC_VP8:
    case RS_CODEC_VP9:
    case RS_CODEC_H265:
        return RS_CODEC_BACKEND_WIN_MF;
    case RS_CODEC_RAW:
    case RS_CODEC_QUIC:
    case RS_CODEC_LZ:
    case RS_CODEC_GLZ:
    case RS_CODEC_LZ4:
    default:
        return RS_CODEC_BACKEND_BUILTIN_SW;
    }
}
