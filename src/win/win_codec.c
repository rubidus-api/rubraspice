/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>

#include "win_codec.h"
#include "rs_core.h"
#include "rs_spice_proto.h"

#include "proven/types.h"

#include <string.h>

typedef HRESULT (WINAPI *rs_mf_startup_fn)(ULONG version, DWORD flags);
typedef HRESULT (WINAPI *rs_mf_shutdown_fn)(void);
typedef HRESULT (WINAPI *rs_mf_create_media_type_fn)(IMFMediaType **ppMFType);
typedef HRESULT (WINAPI *rs_mf_create_sample_fn)(IMFSample **ppIMFSample);
typedef HRESULT (WINAPI *rs_mf_create_mem_buf_fn)(DWORD cbMaxLength, IMFMediaBuffer **ppBuffer);
typedef HRESULT (WINAPI *rs_mf_enum_ex_fn)(
    GUID guidCategory,
    UINT32 Flags,
    const MFT_REGISTER_TYPE_INFO *pInputType,
    const MFT_REGISTER_TYPE_INFO *pOutputType,
    IMFActivate ***pppMFTActivate,
    UINT32 *pnumMFTActivate);

typedef struct {
    bool          active;
    uint32_t      stream_id;
    uint32_t      codec_type;
    uint32_t      width;
    uint32_t      height;
    IMFTransform *mft;
} rs_mf_stream_slot_t;

struct rs_win_codec_ctx {
    proven_allocator_t         alloc;
    bool                       com_owned;
    IWICImagingFactory        *wic;
    HMODULE                    mfplat;
    bool                       mf_started;
    rs_mf_startup_fn           pMFStartup;
    rs_mf_shutdown_fn          pMFShutdown;
    rs_mf_create_media_type_fn pMFCreateMediaType;
    rs_mf_create_sample_fn     pMFCreateSample;
    rs_mf_create_mem_buf_fn    pMFCreateMemoryBuffer;
    rs_mf_enum_ex_fn           pMFTEnumEx;
    rs_mf_stream_slot_t        slots[RS_DISPLAY_MAX_STREAMS];
};

static uint8_t rs_clamp_u8(int v) {
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static bool rs_nv12_to_bgrx(
    const uint8_t *nv12,
    size_t nv12_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint8_t *out_bgra) {
    if (nv12 == nullptr || out_bgra == nullptr || width == 0u || height == 0u) {
        return false;
    }
    if (stride < width) stride = width;
    size_t y_plane_bytes = 0u;
    size_t uv_rows = ((size_t)height + 1u) / 2u;
    size_t uv_plane_bytes = 0u;
    size_t total_need = 0u;
    if (PROVEN_CKD_MUL(&y_plane_bytes, (size_t)stride, (size_t)height) ||
        PROVEN_CKD_MUL(&uv_plane_bytes, (size_t)stride, uv_rows) ||
        PROVEN_CKD_ADD(&total_need, y_plane_bytes, uv_plane_bytes) ||
        nv12_len < total_need) {
        return false;
    }

    const uint8_t *y_plane = nv12;
    const uint8_t *uv_plane = nv12 + y_plane_bytes;
    for (uint32_t y = 0u; y < height; ++y) {
        const uint8_t *yr = y_plane + (size_t)y * (size_t)stride;
        const uint8_t *uvr = uv_plane + (size_t)(y >> 1) * (size_t)stride;
        uint8_t *dst = out_bgra + (size_t)y * (size_t)width * 4u;
        for (uint32_t x = 0u; x < width; ++x) {
            int yv = (int)yr[x] - 16;
            size_t uv_idx = (size_t)(x & ~1u);
            int u = 0;
            int v = 0;
            if (uv_idx + 1u < (size_t)stride) {
                u = (int)uvr[uv_idx + 0u] - 128;
                v = (int)uvr[uv_idx + 1u] - 128;
            } else if (uv_idx < (size_t)stride) {
                u = (int)uvr[uv_idx] - 128;
            }
            int c = 298 * (yv < 0 ? 0 : yv);
            int r = (c + 409 * v + 128) >> 8;
            int g = (c - 100 * u - 208 * v + 128) >> 8;
            int b = (c + 516 * u + 128) >> 8;
            dst[x * 4u + 0u] = rs_clamp_u8(b);
            dst[x * 4u + 1u] = rs_clamp_u8(g);
            dst[x * 4u + 2u] = rs_clamp_u8(r);
            dst[x * 4u + 3u] = 0xffu;
        }
    }
    return true;
}

static bool rs_codec_type_to_mf_guid(uint32_t codec_type, GUID *out_guid) {
    switch (codec_type) {
    case RS_SPICE_VIDEO_CODEC_H264: *out_guid = MFVideoFormat_H264; return true;
    case RS_SPICE_VIDEO_CODEC_VP8:  *out_guid = MFVideoFormat_VP80; return true;
    case RS_SPICE_VIDEO_CODEC_VP9:  *out_guid = MFVideoFormat_VP90; return true;
    default: return false;
    }
}

static void rs_win_codec_load_mf(rs_win_codec_ctx_t *c) {
    c->mfplat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (c->mfplat == nullptr) return;

    FARPROC fp_start = GetProcAddress(c->mfplat, "MFStartup");
    FARPROC fp_stop = GetProcAddress(c->mfplat, "MFShutdown");
    FARPROC fp_mt = GetProcAddress(c->mfplat, "MFCreateMediaType");
    FARPROC fp_samp = GetProcAddress(c->mfplat, "MFCreateSample");
    FARPROC fp_buf = GetProcAddress(c->mfplat, "MFCreateMemoryBuffer");
    FARPROC fp_enum = GetProcAddress(c->mfplat, "MFTEnumEx");
    if (!fp_start || !fp_stop || !fp_mt || !fp_samp || !fp_buf || !fp_enum) {
        FreeLibrary(c->mfplat);
        c->mfplat = nullptr;
        return;
    }

    memcpy(&c->pMFStartup, &fp_start, sizeof(fp_start));
    memcpy(&c->pMFShutdown, &fp_stop, sizeof(fp_stop));
    memcpy(&c->pMFCreateMediaType, &fp_mt, sizeof(fp_mt));
    memcpy(&c->pMFCreateSample, &fp_samp, sizeof(fp_samp));
    memcpy(&c->pMFCreateMemoryBuffer, &fp_buf, sizeof(fp_buf));
    memcpy(&c->pMFTEnumEx, &fp_enum, sizeof(fp_enum));

    if (SUCCEEDED(c->pMFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
        c->mf_started = true;
    } else {
        FreeLibrary(c->mfplat);
        c->mfplat = nullptr;
    }
}

proven_err_t rs_win_codec_create(rs_win_codec_ctx_t **out_ctx) {
    if (out_ctx == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_ctx = nullptr;

    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_codec_ctx_t), 8u);
    if (!proven_is_ok(mem.err)) return mem.err;
    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)mem.value.ptr;
    memset(c, 0, sizeof(*c));
    c->alloc = alloc;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        c->com_owned = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        alloc.free_fn(alloc.ctx, c);
        return PROVEN_ERR_INVALID_STATE;
    }

    hr = CoCreateInstance(
        &CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory,
        (void **)&c->wic);
    if (FAILED(hr) || c->wic == nullptr) {
        if (c->com_owned) CoUninitialize();
        alloc.free_fn(alloc.ctx, c);
        return PROVEN_ERR_INVALID_STATE;
    }

    rs_win_codec_load_mf(c);
    *out_ctx = c;
    return PROVEN_OK;
}

void rs_win_codec_destroy(rs_win_codec_ctx_t *c) {
    if (c == nullptr) return;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (c->slots[i].mft != nullptr) {
            IMFTransform_Release(c->slots[i].mft);
            c->slots[i].mft = nullptr;
        }
    }
    if (c->mf_started && c->pMFShutdown != nullptr) {
        c->pMFShutdown();
    }
    if (c->mfplat != nullptr) {
        FreeLibrary(c->mfplat);
    }
    if (c->wic != nullptr) {
        IWICImagingFactory_Release(c->wic);
    }
    if (c->com_owned) {
        CoUninitialize();
    }
    proven_allocator_t alloc = c->alloc;
    alloc.free_fn(alloc.ctx, c);
}

proven_err_t rs_win_decode_jpeg(
    void *ctx,
    proven_mem_view_t jpeg_bytes,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)ctx;
    if (c == nullptr || c->wic == nullptr || jpeg_bytes.ptr == nullptr || jpeg_bytes.size == 0u ||
        out_bgra == nullptr || expected_w == 0u || expected_h == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (expected_w > (uint32_t)(INT32_MAX / 4) || jpeg_bytes.size > (size_t)UINT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed = 0u;
    proven_err_t verr = rs_surface_validate(&spec, out_size, &needed);
    if (!proven_is_ok(verr)) return verr;

    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICFormatConverter *conv = nullptr;
    proven_err_t res = PROVEN_ERR_INVALID_FORMAT;

    HRESULT hr = IWICImagingFactory_CreateStream(c->wic, &stream);
    if (FAILED(hr) || stream == nullptr) goto cleanup;

    hr = IWICStream_InitializeFromMemory(
        stream, (BYTE *)jpeg_bytes.ptr, (DWORD)jpeg_bytes.size);
    if (FAILED(hr)) goto cleanup;

    hr = IWICImagingFactory_CreateDecoderFromStream(
        c->wic, (IStream *)stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || decoder == nullptr) goto cleanup;

    hr = IWICBitmapDecoder_GetFrame(decoder, 0u, &frame);
    if (FAILED(hr) || frame == nullptr) goto cleanup;

    UINT fw = 0u, fh = 0u;
    hr = IWICBitmapFrameDecode_GetSize(frame, &fw, &fh);
    if (FAILED(hr) || fw != expected_w || fh != expected_h) goto cleanup;

    hr = IWICImagingFactory_CreateFormatConverter(c->wic, &conv);
    if (FAILED(hr) || conv == nullptr) goto cleanup;

    hr = IWICFormatConverter_Initialize(
        conv,
        (IWICBitmapSource *)frame,
        &GUID_WICPixelFormat32bppBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeMedianCut);
    if (FAILED(hr)) goto cleanup;

    hr = IWICFormatConverter_CopyPixels(
        conv,
        nullptr,
        (UINT)(expected_w * 4u),
        (UINT)needed,
        out_bgra);
    if (SUCCEEDED(hr)) {
        res = PROVEN_OK;
    }

cleanup:
    if (conv != nullptr) IWICFormatConverter_Release(conv);
    if (frame != nullptr) IWICBitmapFrameDecode_Release(frame);
    if (decoder != nullptr) IWICBitmapDecoder_Release(decoder);
    if (stream != nullptr) IWICStream_Release(stream);
    return res;
}

static proven_err_t rs_mf_open_decoder(
    rs_win_codec_ctx_t *c,
    uint32_t stream_id,
    uint32_t codec_type,
    uint32_t width,
    uint32_t height,
    rs_mf_stream_slot_t **out_slot) {
    if (!c->mf_started) return PROVEN_ERR_UNSUPPORTED;

    GUID subtype;
    if (!rs_codec_type_to_mf_guid(codec_type, &subtype)) {
        return PROVEN_ERR_UNSUPPORTED;
    }

    rs_mf_stream_slot_t *slot = nullptr;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (c->slots[i].active && c->slots[i].stream_id == stream_id) {
            slot = &c->slots[i];
            break;
        }
        if (slot == nullptr && !c->slots[i].active) {
            slot = &c->slots[i];
        }
    }
    if (slot == nullptr) {
        slot = &c->slots[0];
    }

    if (slot->active && slot->mft != nullptr &&
        slot->codec_type == codec_type && slot->width == width && slot->height == height) {
        *out_slot = slot;
        return PROVEN_OK;
    }

    if (slot->mft != nullptr) {
        IMFTransform_Release(slot->mft);
        slot->mft = nullptr;
    }
    memset(slot, 0, sizeof(*slot));

    MFT_REGISTER_TYPE_INFO in_info = { MFMediaType_Video, subtype };
    MFT_REGISTER_TYPE_INFO out_info = { MFMediaType_Video, MFVideoFormat_NV12 };
    IMFActivate **acts = nullptr;
    UINT32 count = 0u;
    HRESULT hr = c->pMFTEnumEx(
        MFT_CATEGORY_VIDEO_DECODER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        &in_info,
        &out_info,
        &acts,
        &count);
    if (FAILED(hr) || count == 0u || acts == nullptr) {
        if (acts != nullptr) CoTaskMemFree(acts);
        return PROVEN_ERR_UNSUPPORTED;
    }

    IMFTransform *mft = nullptr;
    hr = IMFActivate_ActivateObject(acts[0], &IID_IMFTransform, (void **)&mft);
    for (UINT32 i = 0u; i < count; ++i) {
        IMFActivate_Release(acts[i]);
    }
    CoTaskMemFree(acts);
    if (FAILED(hr) || mft == nullptr) return PROVEN_ERR_UNSUPPORTED;

    IMFMediaType *in_mt = nullptr;
    IMFMediaType *out_mt = nullptr;
    if (FAILED(c->pMFCreateMediaType(&in_mt)) || in_mt == nullptr) goto fail;
    IMFMediaType_SetGUID(in_mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(in_mt, &MF_MT_SUBTYPE, &subtype);
    UINT64 frame_sz = ((UINT64)width << 32) | (UINT64)height;
    IMFMediaType_SetUINT64(in_mt, &MF_MT_FRAME_SIZE, frame_sz);
    if (FAILED(IMFTransform_SetInputType(mft, 0u, in_mt, 0u))) goto fail;

    if (FAILED(c->pMFCreateMediaType(&out_mt)) || out_mt == nullptr) goto fail;
    IMFMediaType_SetGUID(out_mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(out_mt, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    IMFMediaType_SetUINT64(out_mt, &MF_MT_FRAME_SIZE, frame_sz);
    if (FAILED(IMFTransform_SetOutputType(mft, 0u, out_mt, 0u))) goto fail;

    IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFMediaType_Release(in_mt);
    IMFMediaType_Release(out_mt);

    slot->active = true;
    slot->stream_id = stream_id;
    slot->codec_type = codec_type;
    slot->width = width;
    slot->height = height;
    slot->mft = mft;
    *out_slot = slot;
    return PROVEN_OK;

fail:
    if (out_mt != nullptr) IMFMediaType_Release(out_mt);
    if (in_mt != nullptr) IMFMediaType_Release(in_mt);
    IMFTransform_Release(mft);
    return PROVEN_ERR_UNSUPPORTED;
}

proven_err_t rs_win_decode_video(
    void *ctx,
    uint32_t stream_id,
    uint32_t codec_type,
    proven_mem_view_t frame_bytes,
    uint32_t width,
    uint32_t height,
    uint8_t *out_bgra,
    size_t out_size) {
    if (codec_type == RS_SPICE_VIDEO_CODEC_MJPEG) {
        return rs_win_decode_jpeg(ctx, frame_bytes, width, height, out_bgra, out_size);
    }

    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)ctx;
    if (c == nullptr || frame_bytes.ptr == nullptr || frame_bytes.size == 0u ||
        out_bgra == nullptr || width == 0u || height == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (width > (uint32_t)(INT32_MAX / 4) || frame_bytes.size > (size_t)UINT32_MAX) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = width,
        .height = height,
        .stride = (int32_t)(width * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed = 0u;
    proven_err_t verr = rs_surface_validate(&spec, out_size, &needed);
    if (!proven_is_ok(verr)) return verr;

    rs_mf_stream_slot_t *slot = nullptr;
    proven_err_t oerr = rs_mf_open_decoder(c, stream_id, codec_type, width, height, &slot);
    if (!proven_is_ok(oerr)) return oerr;

    IMFSample *in_samp = nullptr;
    IMFMediaBuffer *in_buf = nullptr;
    IMFSample *out_samp = nullptr;
    IMFMediaBuffer *out_buf = nullptr;
    IMFMediaBuffer *locked_out = nullptr;
    proven_err_t res = PROVEN_ERR_INVALID_FORMAT;

    if (FAILED(c->pMFCreateSample(&in_samp)) ||
        FAILED(c->pMFCreateMemoryBuffer((DWORD)frame_bytes.size, &in_buf))) {
        goto cleanup;
    }
    BYTE *dst_p = nullptr;
    if (FAILED(IMFMediaBuffer_Lock(in_buf, &dst_p, nullptr, nullptr)) || dst_p == nullptr) {
        goto cleanup;
    }
    memcpy(dst_p, frame_bytes.ptr, frame_bytes.size);
    IMFMediaBuffer_Unlock(in_buf);
    IMFMediaBuffer_SetCurrentLength(in_buf, (DWORD)frame_bytes.size);
    IMFSample_AddBuffer(in_samp, in_buf);

    if (FAILED(IMFTransform_ProcessInput(slot->mft, 0u, in_samp, 0u))) {
        goto cleanup;
    }

    MFT_OUTPUT_STREAM_INFO osi = { 0 };
    if (FAILED(IMFTransform_GetOutputStreamInfo(slot->mft, 0u, &osi))) goto cleanup;

    DWORD out_cap = osi.cbSize > 0u ? osi.cbSize : ((width * height * 3u) / 2u + 4096u);
    if ((osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) == 0u) {
        if (FAILED(c->pMFCreateSample(&out_samp)) ||
            FAILED(c->pMFCreateMemoryBuffer(out_cap, &out_buf))) {
            goto cleanup;
        }
        IMFSample_AddBuffer(out_samp, out_buf);
    }

    MFT_OUTPUT_DATA_BUFFER odb = { .dwStreamID = 0u, .pSample = out_samp };
    DWORD status = 0u;
    HRESULT hr = IMFTransform_ProcessOutput(slot->mft, 0u, 1u, &odb, &status);
    if (odb.pEvents != nullptr) IMFCollection_Release(odb.pEvents);
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        /* Buffered B/P frame; tell caller to skip blitting uninitialized buffer. */
        res = PROVEN_ERR_AGAIN;
        goto cleanup;
    }
    if (FAILED(hr) || odb.pSample == nullptr) {
        if (odb.pSample != nullptr && odb.pSample != out_samp) {
            IMFSample_Release(odb.pSample);
        }
        goto cleanup;
    }

    if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(odb.pSample, &locked_out)) && locked_out != nullptr) {
        BYTE *nv12_p = nullptr;
        DWORD nv12_len = 0u;
        if (SUCCEEDED(IMFMediaBuffer_Lock(locked_out, &nv12_p, nullptr, &nv12_len)) && nv12_p != nullptr) {
            bool ok = rs_nv12_to_bgrx(nv12_p, nv12_len, width, height, width, out_bgra);
            IMFMediaBuffer_Unlock(locked_out);
            res = ok ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT;
        }
    }
    if (odb.pSample != out_samp && odb.pSample != nullptr) {
        IMFSample_Release(odb.pSample);
    }

cleanup:
    if (locked_out != nullptr) IMFMediaBuffer_Release(locked_out);
    if (out_buf != nullptr) IMFMediaBuffer_Release(out_buf);
    if (out_samp != nullptr) IMFSample_Release(out_samp);
    if (in_buf != nullptr) IMFMediaBuffer_Release(in_buf);
    if (in_samp != nullptr) IMFSample_Release(in_samp);
    return res;
}

#endif /* _WIN32 */
