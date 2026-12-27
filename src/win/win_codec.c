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
#include "win_d3d11.h"
#include "rs_core.h"
#include "rs_spice_proto.h"
#include "rs_video.h"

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
    uint32_t      nv12_stride;
    uint32_t      nv12_plane_h;
    uint64_t      last_used;
    IMFTransform *mft;
} rs_mf_stream_slot_t;

struct rs_win_codec_ctx {
    proven_allocator_t         alloc;
    DWORD                      owner_tid;
    uint64_t                   use_seq;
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
    rs_win_d3d11_nv12_conv_t  *d3d_conv;
    bool                       d3d_conv_attempted;
    uint8_t                    d3d_conv_resets;     /* lost devices recreated (display sleep, driver reset) */
    rs_mf_stream_slot_t        slots[RS_DISPLAY_MAX_STREAMS];
    uint32_t                   opened_mask;            /* codecs that opened a decoder */
    uint32_t                   noted_mask;             /* ... already reported */
    wchar_t                    dec_name[8][96];        /* friendly name per codec */
};

/* Not every mingw-w64 header set declares these attributes. */
static const GUID rs_mf_low_latency = {
    0x9c27891au, 0xed7au, 0x40e1u, { 0x88u, 0xe8u, 0xb2u, 0x27u, 0x27u, 0xa0u, 0x24u, 0xeeu }
};
static const GUID rs_mft_friendly_name = {
    0x314ffbaeu, 0x5b41u, 0x4c95u, { 0x9cu, 0x19u, 0x4eu, 0x7du, 0x58u, 0x6fu, 0xacu, 0xe3u }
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
    uint32_t plane_height,
    uint8_t *out_bgra) {
    if (nv12 == nullptr || out_bgra == nullptr || width == 0u || height == 0u) {
        return false;
    }
    if (stride < width) stride = width;
    if (plane_height < height) plane_height = height;
    size_t y_plane_bytes = 0u;
    size_t uv_rows = ((size_t)height + 1u) / 2u;
    size_t uv_plane_bytes = 0u;
    size_t total_need = 0u;
    if (PROVEN_CKD_MUL(&y_plane_bytes, (size_t)stride, (size_t)plane_height) ||
        PROVEN_CKD_MUL(&uv_plane_bytes, (size_t)stride, uv_rows) ||
        PROVEN_CKD_ADD(&total_need, y_plane_bytes, uv_plane_bytes) ||
        nv12_len < total_need) {
        return false;
    }

    /* 8.8 fixed point, limited range: BT.601, BT.709 */
    static const int k_mat[2][4] = { { 409, 100, 208, 516 }, { 459, 55, 136, 541 } };
    const int *m = k_mat[rs_video_is_bt709(height) ? 1 : 0];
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
            int r = (c + m[0] * v + 128) >> 8;
            int g = (c - m[1] * u - m[2] * v + 128) >> 8;
            int b = (c + m[3] * u + 128) >> 8;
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
    case RS_SPICE_VIDEO_CODEC_H265: *out_guid = MFVideoFormat_HEVC; return true;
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
    c->owner_tid = GetCurrentThreadId();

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

void rs_win_codec_destroy_stream(void *ctx, uint32_t stream_id) {
    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)ctx;
    if (c == nullptr || GetCurrentThreadId() != c->owner_tid) return;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (c->slots[i].active && c->slots[i].stream_id == stream_id) {
            if (c->slots[i].mft != nullptr) {
                IMFTransform_Release(c->slots[i].mft);
            }
            memset(&c->slots[i], 0, sizeof(c->slots[i]));
            return;
        }
    }
}

void rs_win_codec_destroy_all_streams(void *ctx) {
    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)ctx;
    if (c == nullptr || GetCurrentThreadId() != c->owner_tid) return;
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (c->slots[i].mft != nullptr) {
            IMFTransform_Release(c->slots[i].mft);
        }
        memset(&c->slots[i], 0, sizeof(c->slots[i]));
    }
}

void rs_win_codec_destroy(rs_win_codec_ctx_t *c) {
    if (c == nullptr || GetCurrentThreadId() != c->owner_tid) return;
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
    if (c->d3d_conv != nullptr) {
        rs_win_d3d11_nv12_destroy(c->d3d_conv);
        c->d3d_conv = nullptr;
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
    if (GetCurrentThreadId() != c->owner_tid) {
        return PROVEN_ERR_INVALID_STATE;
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
    if (needed > (size_t)UINT32_MAX) return PROVEN_ERR_OVERFLOW;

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

    hr = IWICImagingFactory_CreateDecoder(
        c->wic, &GUID_ContainerFormatJpeg, nullptr, &decoder);
    if (FAILED(hr) || decoder == nullptr) goto cleanup;

    hr = IWICBitmapDecoder_Initialize(
        decoder, (IStream *)stream, WICDecodeMetadataCacheOnDemand);
    if (FAILED(hr)) goto cleanup;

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

static void rs_mf_query_nv12_layout(
    IMFTransform *mft,
    uint32_t req_w,
    uint32_t req_h,
    uint32_t *out_stride,
    uint32_t *out_plane_h) {
    uint32_t stride = req_w;
    uint32_t plane_h = req_h;
    IMFMediaType *cur_mt = nullptr;
    if (SUCCEEDED(IMFTransform_GetOutputCurrentType(mft, 0u, &cur_mt)) && cur_mt != nullptr) {
        UINT64 fsz = 0u;
        if (SUCCEEDED(IMFMediaType_GetUINT64(cur_mt, &MF_MT_FRAME_SIZE, &fsz))) {
            uint32_t fw = (uint32_t)(fsz >> 32);
            uint32_t fh = (uint32_t)(fsz & 0xffffffffu);
            if (fw >= req_w) stride = fw;
            if (fh >= req_h) plane_h = fh;
        }
        UINT32 s_u32 = 0u;
        if (SUCCEEDED(IMFMediaType_GetUINT32(cur_mt, &MF_MT_DEFAULT_STRIDE, &s_u32))) {
            INT32 ds = 0;
            memcpy(&ds, &s_u32, sizeof(ds));
            int64_t abs_s = (ds < 0) ? (-(int64_t)ds) : (int64_t)ds;
            if (abs_s >= (int64_t)req_w && abs_s <= (int64_t)UINT32_MAX) {
                stride = (uint32_t)abs_s;
            }
        }
        IMFMediaType_Release(cur_mt);
    }
    *out_stride = stride;
    *out_plane_h = plane_h;
}

static bool rs_mf_negotiate_output_type(
    IMFTransform *mft,
    uint32_t req_w,
    uint32_t req_h,
    uint32_t *out_stride,
    uint32_t *out_plane_h) {
    for (DWORD idx = 0u; idx < 64u; ++idx) {
        IMFMediaType *avail_mt = nullptr;
        if (FAILED(IMFTransform_GetOutputAvailableType(mft, 0u, idx, &avail_mt)) || avail_mt == nullptr) {
            break;
        }
        GUID sub = { 0 };
        bool ok = SUCCEEDED(IMFMediaType_GetGUID(avail_mt, &MF_MT_SUBTYPE, &sub)) &&
                  memcmp(&sub, &MFVideoFormat_NV12, sizeof(GUID)) == 0 &&
                  SUCCEEDED(IMFTransform_SetOutputType(mft, 0u, avail_mt, 0u));
        IMFMediaType_Release(avail_mt);
        if (ok) {
            rs_mf_query_nv12_layout(mft, req_w, req_h, out_stride, out_plane_h);
            return true;
        }
    }
    return false;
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
    rs_mf_stream_slot_t *free_slot = nullptr;
    rs_mf_stream_slot_t *lru_slot = &c->slots[0];
    for (size_t i = 0u; i < RS_DISPLAY_MAX_STREAMS; ++i) {
        if (c->slots[i].active && c->slots[i].stream_id == stream_id) {
            slot = &c->slots[i];
            break;
        }
        if (!c->slots[i].active && free_slot == nullptr) {
            free_slot = &c->slots[i];
        }
        if (c->slots[i].active && (!lru_slot->active || c->slots[i].last_used < lru_slot->last_used)) {
            lru_slot = &c->slots[i];
        }
    }
    if (slot == nullptr) {
        slot = (free_slot != nullptr) ? free_slot : lru_slot;
    }

    if (slot->active && slot->stream_id == stream_id && slot->mft != nullptr &&
        slot->codec_type == codec_type && slot->width == width && slot->height == height) {
        slot->last_used = ++c->use_seq;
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
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        &in_info,
        &out_info,
        &acts,
        &count);
    if (FAILED(hr) || count == 0u || acts == nullptr) {
        if (acts != nullptr) CoTaskMemFree(acts);
        return PROVEN_ERR_UNSUPPORTED;
    }

    IMFTransform *chosen_mft = nullptr;
    uint32_t nv12_stride = width;
    uint32_t nv12_plane_h = height;
    UINT64 frame_sz = ((UINT64)width << 32) | (UINT64)height;

    for (UINT32 ai = 0u; ai < count && chosen_mft == nullptr; ++ai) {
        IMFTransform *mft = nullptr;
        if (FAILED(IMFActivate_ActivateObject(acts[ai], &IID_IMFTransform, (void **)&mft)) ||
            mft == nullptr) {
            continue;
        }
        /* SPICE sends one frame per message and shows it at once: ask the
         * decoder not to hold frames back for reordering. */
        IMFAttributes *mft_attr = nullptr;
        if (SUCCEEDED(IMFTransform_GetAttributes(mft, &mft_attr)) && mft_attr != nullptr) {
            (void)IMFAttributes_SetUINT32(mft_attr, &rs_mf_low_latency, TRUE);
            IMFAttributes_Release(mft_attr);
        }
        IMFMediaType *in_mt = nullptr;
        bool in_ok = SUCCEEDED(c->pMFCreateMediaType(&in_mt)) && in_mt != nullptr &&
                     SUCCEEDED(IMFMediaType_SetGUID(in_mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)) &&
                     SUCCEEDED(IMFMediaType_SetGUID(in_mt, &MF_MT_SUBTYPE, &subtype)) &&
                     SUCCEEDED(IMFMediaType_SetUINT64(in_mt, &MF_MT_FRAME_SIZE, frame_sz)) &&
                     SUCCEEDED(IMFTransform_SetInputType(mft, 0u, in_mt, 0u));
        if (in_mt != nullptr) IMFMediaType_Release(in_mt);

        if (in_ok &&
            rs_mf_negotiate_output_type(mft, width, height, &nv12_stride, &nv12_plane_h) &&
            SUCCEEDED(IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0))) {
            chosen_mft = mft;
            if (codec_type < 8u && (c->opened_mask & (1u << codec_type)) == 0u) {
                c->opened_mask |= (1u << codec_type);
                LPWSTR fname = nullptr;
                UINT32 flen = 0u;
                c->dec_name[codec_type][0] = L'\0';
                if (SUCCEEDED(IMFActivate_GetAllocatedString(acts[ai], &rs_mft_friendly_name, &fname, &flen)) &&
                    fname != nullptr) {
                    wcsncpy(c->dec_name[codec_type], fname, 95);
                    c->dec_name[codec_type][95] = L'\0';
                    CoTaskMemFree(fname);
                }
            }
        } else {
            IMFTransform_Release(mft);
        }
    }

    for (UINT32 i = 0u; i < count; ++i) {
        IMFActivate_Release(acts[i]);
    }
    CoTaskMemFree(acts);
    if (chosen_mft == nullptr) return PROVEN_ERR_UNSUPPORTED;

    slot->active = true;
    slot->stream_id = stream_id;
    slot->codec_type = codec_type;
    slot->width = width;
    slot->height = height;
    slot->nv12_stride = nv12_stride;
    slot->nv12_plane_h = nv12_plane_h;
    slot->last_used = ++c->use_seq;
    slot->mft = chosen_mft;
    *out_slot = slot;
    return PROVEN_OK;
}

static bool rs_codec_nv12_to_bgra(
    rs_win_codec_ctx_t *c,
    const uint8_t *nv12,
    size_t nv12_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint32_t plane_height,
    uint8_t *out_bgra) {
    if (c != nullptr) {
        if (!c->d3d_conv_attempted) {
            c->d3d_conv_attempted = true;
            c->d3d_conv = rs_win_d3d11_nv12_create(c->alloc);
        }
        if (c->d3d_conv != nullptr &&
            rs_win_d3d11_nv12_to_bgra(
                c->d3d_conv, nv12, nv12_len, width, height, stride, plane_height, out_bgra)) {
            return true;
        }
        if (rs_win_d3d11_nv12_lost(c->d3d_conv) && c->d3d_conv_resets < 8u) {
            ++c->d3d_conv_resets;                /* the CPU converts this frame; the next makes a new device */
            rs_win_d3d11_nv12_destroy(c->d3d_conv);
            c->d3d_conv = nullptr;
            c->d3d_conv_attempted = false;
        }
    }
    return rs_nv12_to_bgrx(nv12, nv12_len, width, height, stride, plane_height, out_bgra);
}

static const GUID rs_iid_IMF2DBuffer2 = {
    0x33ae5ea6u, 0x4316u, 0x436fu, { 0x8du, 0xddu, 0xd7u, 0x3du, 0x22u, 0xf8u, 0x29u, 0xecu }
};

static HRESULT rs_mf_pull_output(
    rs_win_codec_ctx_t *c,
    rs_mf_stream_slot_t *slot,
    uint32_t width,
    uint32_t height,
    IMFSample **out_samp_ret) {
    *out_samp_ret = nullptr;
    IMFSample *alloc_samp = nullptr;

    for (int attempt = 0; attempt < 2; ++attempt) {
        MFT_OUTPUT_STREAM_INFO osi = { 0 };
        HRESULT hr = IMFTransform_GetOutputStreamInfo(slot->mft, 0u, &osi);
        if (FAILED(hr)) return hr;

        if ((osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) == 0u) {
            size_t out_est = 0u;
            if (osi.cbSize > 0u) {
                out_est = (size_t)osi.cbSize;
            } else {
                size_t px = 0u, uv = 0u;
                if (PROVEN_CKD_MUL(&px, (size_t)width, (size_t)height) ||
                    PROVEN_CKD_MUL(&uv, px, 3u) ||
                    PROVEN_CKD_ADD(&out_est, uv / 2u, 4096u)) {
                    return E_OUTOFMEMORY;
                }
            }
            if (out_est > (size_t)UINT32_MAX) return E_OUTOFMEMORY;
            IMFMediaBuffer *alloc_buf = nullptr;
            if (FAILED(c->pMFCreateSample(&alloc_samp)) ||
                FAILED(c->pMFCreateMemoryBuffer((DWORD)out_est, &alloc_buf)) ||
                FAILED(IMFSample_AddBuffer(alloc_samp, alloc_buf))) {
                if (alloc_buf != nullptr) IMFMediaBuffer_Release(alloc_buf);
                if (alloc_samp != nullptr) IMFSample_Release(alloc_samp);
                return E_FAIL;
            }
            IMFMediaBuffer_Release(alloc_buf);
        }

        MFT_OUTPUT_DATA_BUFFER odb = { .dwStreamID = 0u, .pSample = alloc_samp };
        DWORD status = 0u;
        hr = IMFTransform_ProcessOutput(slot->mft, 0u, 1u, &odb, &status);
        if (odb.pEvents != nullptr) IMFCollection_Release(odb.pEvents);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (odb.pSample != nullptr) IMFSample_Release(odb.pSample);
            if (alloc_samp != nullptr && odb.pSample != alloc_samp) IMFSample_Release(alloc_samp);
            alloc_samp = nullptr;
            if (!rs_mf_negotiate_output_type(
                    slot->mft, width, height, &slot->nv12_stride, &slot->nv12_plane_h)) {
                return E_FAIL;
            }
            continue;
        }
        if (FAILED(hr) || odb.pSample == nullptr) {
            if (odb.pSample != nullptr) IMFSample_Release(odb.pSample);
            if (alloc_samp != nullptr && odb.pSample != alloc_samp) IMFSample_Release(alloc_samp);
            return FAILED(hr) ? hr : E_FAIL;
        }
        if (alloc_samp != nullptr && odb.pSample != alloc_samp) {
            IMFSample_Release(alloc_samp);
        }
        *out_samp_ret = odb.pSample;
        return S_OK;
    }
    return E_FAIL;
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
    if (GetCurrentThreadId() != c->owner_tid) {
        return PROVEN_ERR_INVALID_STATE;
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
    IMFSample *res_samp = nullptr;
    IMFSample *drained_samp = nullptr;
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
    (void)IMFMediaBuffer_Unlock(in_buf);
    if (FAILED(IMFMediaBuffer_SetCurrentLength(in_buf, (DWORD)frame_bytes.size)) ||
        FAILED(IMFSample_AddBuffer(in_samp, in_buf))) {
        goto cleanup;
    }

    HRESULT in_hr = IMFTransform_ProcessInput(slot->mft, 0u, in_samp, 0u);
    if (in_hr == MF_E_NOTACCEPTING) {
        for (int drain = 0; drain < 4; ++drain) {
            IMFSample *next_samp = nullptr;
            HRESULT dhr = rs_mf_pull_output(c, slot, width, height, &next_samp);
            if (FAILED(dhr) || next_samp == nullptr) break;
            if (drained_samp != nullptr) IMFSample_Release(drained_samp);
            drained_samp = next_samp;
        }
        in_hr = IMFTransform_ProcessInput(slot->mft, 0u, in_samp, 0u);
    }
    if (FAILED(in_hr)) {
        if (drained_samp != nullptr) {
            res_samp = drained_samp;
            drained_samp = nullptr;
        } else {
            goto cleanup;
        }
    }

    if (res_samp == nullptr) {
        HRESULT out_hr = rs_mf_pull_output(c, slot, width, height, &res_samp);
        if (FAILED(out_hr) || res_samp == nullptr) {
            if (drained_samp != nullptr) {
                res_samp = drained_samp;
                drained_samp = nullptr;
            } else {
                if (out_hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                    res = PROVEN_ERR_AGAIN;
                }
                goto cleanup;
            }
        }
    }

    DWORD buf_count = 0u;
    IMFMediaBuffer *raw_buf = nullptr;
    bool decoded = false;
    if (SUCCEEDED(IMFSample_GetBufferCount(res_samp, &buf_count)) && buf_count == 1u &&
        SUCCEEDED(IMFSample_GetBufferByIndex(res_samp, 0u, &raw_buf)) && raw_buf != nullptr) {
        IMF2DBuffer2 *buf2d = nullptr;
        if (SUCCEEDED(IMFMediaBuffer_QueryInterface(raw_buf, &rs_iid_IMF2DBuffer2, (void **)&buf2d)) &&
            buf2d != nullptr) {
            BYTE *scan0 = nullptr;
            LONG pitch = 0;
            BYTE *buf_start = nullptr;
            DWORD buf_len = 0u;
            if (SUCCEEDED(IMF2DBuffer2_Lock2DSize(
                    buf2d, MF2DBuffer_LockFlags_Read, &scan0, &pitch, &buf_start, &buf_len))) {
                if (scan0 != nullptr && buf_start != nullptr && pitch > 0 &&
                    (size_t)pitch >= (size_t)width && scan0 >= buf_start &&
                    (size_t)(scan0 - buf_start) <= (size_t)buf_len) {
                    size_t avail = (size_t)buf_len - (size_t)(scan0 - buf_start);
                    size_t ph = (slot->nv12_plane_h >= height) ? slot->nv12_plane_h : height;
                    decoded = rs_codec_nv12_to_bgra(
                        c, scan0, avail, width, height, (uint32_t)pitch, (uint32_t)ph, out_bgra);
                    if (decoded) {
                        res = PROVEN_OK;
                    }
                }
                (void)IMF2DBuffer2_Unlock2D(buf2d);
            }
            IMF2DBuffer2_Release(buf2d);
        }
        IMFMediaBuffer_Release(raw_buf);
    }

    if (!decoded &&
        SUCCEEDED(IMFSample_ConvertToContiguousBuffer(res_samp, &locked_out)) && locked_out != nullptr) {
        BYTE *nv12_p = nullptr;
        DWORD nv12_len = 0u;
        if (SUCCEEDED(IMFMediaBuffer_Lock(locked_out, &nv12_p, nullptr, &nv12_len)) && nv12_p != nullptr) {
            bool ok = rs_codec_nv12_to_bgra(
                c, nv12_p, nv12_len, width, height, slot->nv12_stride, slot->nv12_plane_h, out_bgra);
            (void)IMFMediaBuffer_Unlock(locked_out);
            res = ok ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT;
        }
    }

cleanup:
    if (locked_out != nullptr) IMFMediaBuffer_Release(locked_out);
    if (res_samp != nullptr) IMFSample_Release(res_samp);
    if (drained_samp != nullptr) IMFSample_Release(drained_samp);
    if (in_buf != nullptr) IMFMediaBuffer_Release(in_buf);
    if (in_samp != nullptr) IMFSample_Release(in_samp);
    return res;
}


uint32_t rs_win_codec_probe_video_decoders(void) {
    static const uint8_t k_codecs[] = {
        RS_SPICE_VIDEO_CODEC_H264, RS_SPICE_VIDEO_CODEC_VP8,
        RS_SPICE_VIDEO_CODEC_VP9, RS_SPICE_VIDEO_CODEC_H265,
    };
    HMODULE mfplat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (mfplat == nullptr) return 0u;
    FARPROC fp_start = GetProcAddress(mfplat, "MFStartup");
    FARPROC fp_stop = GetProcAddress(mfplat, "MFShutdown");
    FARPROC fp_enum = GetProcAddress(mfplat, "MFTEnumEx");
    uint32_t mask = 0u;
    if (fp_start != nullptr && fp_stop != nullptr && fp_enum != nullptr) {
        rs_mf_startup_fn p_start;
        rs_mf_shutdown_fn p_stop;
        rs_mf_enum_ex_fn p_enum;
        memcpy(&p_start, &fp_start, sizeof(fp_start));
        memcpy(&p_stop, &fp_stop, sizeof(fp_stop));
        memcpy(&p_enum, &fp_enum, sizeof(fp_enum));
        HRESULT chr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(p_start(MF_VERSION, MFSTARTUP_NOSOCKET))) {
            for (size_t i = 0u; i < sizeof(k_codecs); ++i) {
                GUID sub;
                if (!rs_codec_type_to_mf_guid(k_codecs[i], &sub)) continue;
                MFT_REGISTER_TYPE_INFO in_info = { MFMediaType_Video, sub };
                MFT_REGISTER_TYPE_INFO out_info = { MFMediaType_Video, MFVideoFormat_NV12 };
                IMFActivate **acts = nullptr;
                UINT32 count = 0u;
                /* Same flags as rs_mf_open_decoder: only decoders it can use. */
                if (SUCCEEDED(p_enum(MFT_CATEGORY_VIDEO_DECODER,
                                     MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                                     &in_info, &out_info, &acts, &count)) &&
                    count > 0u) {
                    mask |= (1u << k_codecs[i]);
                }
                if (acts != nullptr) {
                    for (UINT32 k = 0u; k < count; ++k) IMFActivate_Release(acts[k]);
                    CoTaskMemFree(acts);
                }
            }
            p_stop();
        }
        if (SUCCEEDED(chr)) CoUninitialize();
    }
    FreeLibrary(mfplat);
    return mask;
}

bool rs_win_codec_take_decoder_note(void *ctx, uint8_t *out_codec, char *name, size_t name_cap) {
    rs_win_codec_ctx_t *c = (rs_win_codec_ctx_t *)ctx;
    if (c == nullptr || out_codec == nullptr || GetCurrentThreadId() != c->owner_tid) return false;
    uint32_t pending = c->opened_mask & ~c->noted_mask;
    for (uint8_t k = 0u; k < 8u; ++k) {
        if ((pending & (1u << k)) == 0u) continue;
        c->noted_mask |= (1u << k);
        *out_codec = k;
        if (name != nullptr && name_cap > 0u) {
            name[0] = '\0';
            if (c->dec_name[k][0] != L'\0' &&
                WideCharToMultiByte(CP_UTF8, 0, c->dec_name[k], -1, name, (int)name_cap, nullptr, nullptr) <= 0) {
                name[0] = '\0';
            }
            name[name_cap - 1u] = '\0';
        }
        return true;
    }
    return false;
}

#endif /* _WIN32 */
