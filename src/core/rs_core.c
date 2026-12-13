/* SPDX-License-Identifier: MIT */
#include "rs_core.h"
#include "rs_codec.h"

#include <limits.h>

proven_u8str_view_t rs_version_string(void) {
    return PROVEN_LIT("0.1.0-dev");
}

proven_err_t rs_surface_validate(
    const rs_surface_spec_t *spec,
    size_t max_bytes,
    size_t *out_total_bytes) {
    if (spec == nullptr || max_bytes == 0) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (spec->width == 0 || spec->height == 0 || spec->bytes_per_pixel != 4) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (spec->stride == 0 || spec->stride == INT32_MIN) {
        return PROVEN_ERR_INVALID_ARG;
    }

    uint64_t abs_stride_u64 = (spec->stride < 0)
        ? (uint64_t)(-(int64_t)spec->stride)
        : (uint64_t)spec->stride;
    if (abs_stride_u64 > (uint64_t)SIZE_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }
    size_t abs_stride = (size_t)abs_stride_u64;

    size_t min_row_bytes = 0;
    if (PROVEN_CKD_MUL(&min_row_bytes, (size_t)spec->width, (size_t)spec->bytes_per_pixel)) {
        return PROVEN_ERR_OVERFLOW;
    }
    if (abs_stride < min_row_bytes) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t total_bytes = 0;
    if (PROVEN_CKD_MUL(&total_bytes, abs_stride, (size_t)spec->height)) {
        return PROVEN_ERR_OVERFLOW;
    }
    if (total_bytes > max_bytes) {
        return PROVEN_ERR_OVERFLOW;
    }

    if (out_total_bytes != nullptr) {
        *out_total_bytes = total_bytes;
    }
    return PROVEN_OK;
}

rs_codec_backend_t rs_codec_preferred_backend(rs_codec_id_t codec) {
    switch (codec) {
    case RS_CODEC_JPEG:
    case RS_CODEC_MJPEG:
        return RS_CODEC_BACKEND_WIN_WIC;
    case RS_CODEC_H264:
    case RS_CODEC_VP8:
    case RS_CODEC_VP9:
        return RS_CODEC_BACKEND_WIN_MF;
    case RS_CODEC_RAW:
    case RS_CODEC_QUIC:
    case RS_CODEC_LZ:
    case RS_CODEC_GLZ:
    default:
        return RS_CODEC_BACKEND_BUILTIN_SW;
    }
}
