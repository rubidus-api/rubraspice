/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>

#include "win_audio.h"
#include "win_log.h"
#include "rs_audio.h"

#include <math.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

static const GUID k_clsid_mmdev_enum = {
    0xbcde0395u, 0xe52fu, 0x467cu,
    { 0x8eu, 0x3du, 0xc4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2eu }
};
static const GUID k_iid_mmdev_enum = {
    0xa95664d2u, 0x9614u, 0x4f35u,
    { 0xa7u, 0x46u, 0xdeu, 0x8du, 0xb6u, 0x36u, 0x17u, 0xe6u }
};
static const GUID k_iid_audio_client = {
    0x1cb9ad4cu, 0xdbfau, 0x4c32u,
    { 0xb1u, 0x78u, 0xc2u, 0xf5u, 0x68u, 0xa7u, 0x03u, 0xb2u }
};
static const GUID k_iid_audio_render = {
    0xf294acfcu, 0x3146u, 0x4483u,
    { 0xa7u, 0xbfu, 0xadu, 0xdcu, 0xa7u, 0xc2u, 0x60u, 0xe2u }
};
static const GUID k_iid_audio_capture = {
    0xc8adbd64u, 0xe71eu, 0x48a0u,
    { 0xa4u, 0xdeu, 0x18u, 0x5cu, 0x39u, 0x5cu, 0xd3u, 0x17u }
};
static const GUID k_iid_simple_vol = {
    0x87ce5498u, 0x68d6u, 0x44e5u,
    { 0x92u, 0x15u, 0x6du, 0xa4u, 0x7eu, 0xf8u, 0x83u, 0xd8u }
};
static const GUID k_mf_audio_format_opus = {
    0x0000704fu, 0x0000u, 0x0010u,
    { 0x80u, 0x00u, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u }
};
static const GUID k_subfmt_pcm = {
    0x00000001u, 0x0000u, 0x0010u,
    { 0x80u, 0x00u, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u }
};
static const GUID k_subfmt_ieee_float = {
    0x00000003u, 0x0000u, 0x0010u,
    { 0x80u, 0x00u, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u }
};

typedef HRESULT (WINAPI *rs_aud_mf_startup_fn)(ULONG version, DWORD flags);
typedef HRESULT (WINAPI *rs_aud_mf_shutdown_fn)(void);
typedef HRESULT (WINAPI *rs_aud_mf_create_mt_fn)(IMFMediaType **ppMFType);
typedef HRESULT (WINAPI *rs_aud_mf_create_sample_fn)(IMFSample **ppIMFSample);
typedef HRESULT (WINAPI *rs_aud_mf_create_buf_fn)(DWORD cbMaxLength, IMFMediaBuffer **ppBuffer);
typedef HRESULT (WINAPI *rs_aud_mf_enum_ex_fn)(
    GUID guidCategory,
    UINT32 Flags,
    const MFT_REGISTER_TYPE_INFO *pInputType,
    const MFT_REGISTER_TYPE_INFO *pOutputType,
    IMFActivate ***pppMFTActivate,
    UINT32 *pnumMFTActivate);

typedef struct {
    HMODULE                   mfplat;
    bool                      mf_started;
    rs_aud_mf_startup_fn      pMFStartup;
    rs_aud_mf_shutdown_fn     pMFShutdown;
    rs_aud_mf_create_mt_fn    pMFCreateMediaType;
    rs_aud_mf_create_sample_fn pMFCreateSample;
    rs_aud_mf_create_buf_fn   pMFCreateMemoryBuffer;
    rs_aud_mf_enum_ex_fn      pMFTEnumEx;
} rs_win_mf_audio_api_t;

static bool rs_win_mf_audio_load(rs_win_mf_audio_api_t *api) {
    memset(api, 0, sizeof(*api));
    api->mfplat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (api->mfplat == nullptr) return false;

    FARPROC fp_start = GetProcAddress(api->mfplat, "MFStartup");
    FARPROC fp_stop = GetProcAddress(api->mfplat, "MFShutdown");
    FARPROC fp_mt = GetProcAddress(api->mfplat, "MFCreateMediaType");
    FARPROC fp_samp = GetProcAddress(api->mfplat, "MFCreateSample");
    FARPROC fp_buf = GetProcAddress(api->mfplat, "MFCreateMemoryBuffer");
    FARPROC fp_enum = GetProcAddress(api->mfplat, "MFTEnumEx");
    if (!fp_start || !fp_stop || !fp_mt || !fp_samp || !fp_buf || !fp_enum) {
        FreeLibrary(api->mfplat);
        api->mfplat = nullptr;
        return false;
    }
    memcpy(&api->pMFStartup, &fp_start, sizeof(fp_start));
    memcpy(&api->pMFShutdown, &fp_stop, sizeof(fp_stop));
    memcpy(&api->pMFCreateMediaType, &fp_mt, sizeof(fp_mt));
    memcpy(&api->pMFCreateSample, &fp_samp, sizeof(fp_samp));
    memcpy(&api->pMFCreateMemoryBuffer, &fp_buf, sizeof(fp_buf));
    memcpy(&api->pMFTEnumEx, &fp_enum, sizeof(fp_enum));

    if (FAILED(api->pMFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
        FreeLibrary(api->mfplat);
        api->mfplat = nullptr;
        return false;
    }
    api->mf_started = true;
    return true;
}

static void rs_win_mf_audio_unload(rs_win_mf_audio_api_t *api) {
    if (api->mf_started && api->pMFShutdown != nullptr) {
        (void)api->pMFShutdown();
        api->mf_started = false;
    }
    if (api->mfplat != nullptr) {
        FreeLibrary(api->mfplat);
        api->mfplat = nullptr;
    }
}

static bool rs_win_audio_probe_opus_mft(bool encoder) {
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_owned = SUCCEEDED(hr_com);
    if (!com_owned && hr_com != RPC_E_CHANGED_MODE) {
        return false;
    }
    rs_win_mf_audio_api_t api;
    bool found = false;
    if (rs_win_mf_audio_load(&api)) {
        MFT_REGISTER_TYPE_INFO in_t = {
            MFMediaType_Audio,
            encoder ? MFAudioFormat_PCM : k_mf_audio_format_opus
        };
        MFT_REGISTER_TYPE_INFO out_t = {
            MFMediaType_Audio,
            encoder ? k_mf_audio_format_opus : MFAudioFormat_PCM
        };
        IMFActivate **acts = nullptr;
        UINT32 count = 0u;
        HRESULT hr = api.pMFTEnumEx(
            encoder ? MFT_CATEGORY_AUDIO_ENCODER : MFT_CATEGORY_AUDIO_DECODER,
            MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
            &in_t,
            encoder ? &out_t : nullptr,
            &acts,
            &count);
        if (SUCCEEDED(hr) && count > 0u && acts != nullptr) {
            found = true;
            for (UINT32 i = 0u; i < count; ++i) {
                IMFActivate_Release(acts[i]);
            }
        }
        if (acts != nullptr) CoTaskMemFree(acts);
        rs_win_mf_audio_unload(&api);
    }
    if (com_owned) CoUninitialize();
    return found;
}

bool rs_win_audio_probe_opus_decoder(void) {
    return rs_win_audio_probe_opus_mft(false);
}

bool rs_win_audio_probe_opus_encoder(void) {
    return rs_win_audio_probe_opus_mft(true);
}

static IMFMediaType *rs_mf_make_audio_mt(
    const rs_win_mf_audio_api_t *api,
    const GUID *subtype,
    uint32_t channels,
    uint32_t freq,
    uint32_t bits) {
    IMFMediaType *mt = nullptr;
    if (FAILED(api->pMFCreateMediaType(&mt)) || mt == nullptr) return nullptr;
    UINT32 block_align = (channels * bits) / 8u;
    UINT32 avg_bps = freq * block_align;
    bool ok = SUCCEEDED(IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio)) &&
              SUCCEEDED(IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, subtype)) &&
              SUCCEEDED(IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_NUM_CHANNELS, channels)) &&
              SUCCEEDED(IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_SAMPLES_PER_SECOND, freq)) &&
              SUCCEEDED(IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, bits)) &&
              SUCCEEDED(IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BLOCK_ALIGNMENT, block_align)) &&
              SUCCEEDED(IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, avg_bps));
    if (!ok) {
        IMFMediaType_Release(mt);
        return nullptr;
    }
    return mt;
}

typedef struct {
    rs_win_mf_audio_api_t api;
    IMFTransform         *mft;
    uint32_t              channels;
    uint32_t              freq;
    bool                  out_float;
    uint32_t              out_channels;
} rs_win_opus_mft_t;

static void rs_opus_mft_close(rs_win_opus_mft_t *o) {
    if (o->mft != nullptr) {
        (void)IMFTransform_ProcessMessage(o->mft, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        IMFTransform_Release(o->mft);
        o->mft = nullptr;
    }
    rs_win_mf_audio_unload(&o->api);
    o->channels = 0u;
    o->freq = 0u;
    o->out_float = false;
    o->out_channels = 0u;
}

static bool rs_opus_mft_select_output(
    const rs_win_mf_audio_api_t *api,
    IMFTransform *mft,
    bool encoder,
    uint32_t channels,
    uint32_t freq,
    bool *out_float,
    uint32_t *out_ch) {
    bool chosen_float = false;
    uint32_t chosen_ch = channels;
    bool out_ok = false;

    if (encoder) {
        IMFMediaType *omt = rs_mf_make_audio_mt(
            api, &k_mf_audio_format_opus, channels, freq, 16u);
        out_ok = (omt != nullptr && SUCCEEDED(IMFTransform_SetOutputType(mft, 0u, omt, 0u)));
        if (omt != nullptr) IMFMediaType_Release(omt);
        if (!out_ok) {
            IMFMediaType *avail = nullptr;
            for (DWORD idx = 0u; SUCCEEDED(IMFTransform_GetOutputAvailableType(mft, 0u, idx, &avail)); ++idx) {
                GUID sub = { 0 };
                if (SUCCEEDED(IMFMediaType_GetGUID(avail, &MF_MT_SUBTYPE, &sub)) &&
                    memcmp(&sub, &k_mf_audio_format_opus, sizeof(GUID)) == 0) {
                    out_ok = SUCCEEDED(IMFTransform_SetOutputType(mft, 0u, avail, 0u));
                }
                IMFMediaType_Release(avail);
                avail = nullptr;
                if (out_ok) break;
            }
        }
    } else {
        IMFMediaType *avail = nullptr;
        for (DWORD pass = 0u; pass < 2u && !out_ok; ++pass) {
            const GUID *want_sub = (pass == 0u) ? &MFAudioFormat_PCM : &MFAudioFormat_Float;
            UINT32 want_bits = (pass == 0u) ? 16u : 32u;
            for (DWORD idx = 0u; SUCCEEDED(IMFTransform_GetOutputAvailableType(mft, 0u, idx, &avail)); ++idx) {
                GUID sub = { 0 };
                UINT32 ch = 0u;
                UINT32 sr = 0u;
                UINT32 bits = 0u;
                if (SUCCEEDED(IMFMediaType_GetGUID(avail, &MF_MT_SUBTYPE, &sub)) &&
                    memcmp(&sub, want_sub, sizeof(GUID)) == 0 &&
                    SUCCEEDED(IMFMediaType_GetUINT32(avail, &MF_MT_AUDIO_NUM_CHANNELS, &ch)) &&
                    SUCCEEDED(IMFMediaType_GetUINT32(avail, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)) &&
                    SUCCEEDED(IMFMediaType_GetUINT32(avail, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) &&
                    ch >= 1u && ch <= RS_AUDIO_MAX_CHANNELS &&
                    sr == freq && bits == want_bits &&
                    SUCCEEDED(IMFTransform_SetOutputType(mft, 0u, avail, 0u))) {
                    out_ok = true;
                    chosen_float = (pass == 1u);
                    chosen_ch = ch;
                }
                IMFMediaType_Release(avail);
                avail = nullptr;
                if (out_ok) break;
            }
        }
    }
    if (out_ok) {
        if (out_float != nullptr) *out_float = chosen_float;
        if (out_ch != nullptr) *out_ch = chosen_ch;
    }
    return out_ok;
}

static bool rs_opus_mft_open(
    rs_win_opus_mft_t *o,
    bool encoder,
    uint32_t channels,
    uint32_t freq) {
    if (o->mft != nullptr && o->channels == channels && o->freq == freq) {
        return true;
    }
    rs_opus_mft_close(o);
    if (!rs_win_mf_audio_load(&o->api)) return false;

    MFT_REGISTER_TYPE_INFO in_t = {
        MFMediaType_Audio,
        encoder ? MFAudioFormat_PCM : k_mf_audio_format_opus
    };
    MFT_REGISTER_TYPE_INFO out_t = {
        MFMediaType_Audio,
        encoder ? k_mf_audio_format_opus : MFAudioFormat_PCM
    };
    IMFActivate **acts = nullptr;
    UINT32 count = 0u;
    HRESULT hr = o->api.pMFTEnumEx(
        encoder ? MFT_CATEGORY_AUDIO_ENCODER : MFT_CATEGORY_AUDIO_DECODER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        &in_t,
        encoder ? &out_t : nullptr,
        &acts,
        &count);
    if (FAILED(hr) || count == 0u || acts == nullptr) {
        if (acts != nullptr) CoTaskMemFree(acts);
        rs_win_mf_audio_unload(&o->api);
        return false;
    }

    IMFTransform *chosen = nullptr;
    bool chosen_float = false;
    uint32_t chosen_ch = channels;
    for (UINT32 ai = 0u; ai < count && chosen == nullptr; ++ai) {
        IMFTransform *mft = nullptr;
        if (FAILED(IMFActivate_ActivateObject(acts[ai], &IID_IMFTransform, (void **)&mft)) ||
            mft == nullptr) {
            continue;
        }
        IMFMediaType *in_mt = rs_mf_make_audio_mt(
            &o->api, encoder ? &MFAudioFormat_PCM : &k_mf_audio_format_opus,
            channels, freq, 16u);
        bool in_ok = false;
        if (in_mt != nullptr) {
            if (!encoder) {
                /* RFC 7845 OpusHead (19 bytes) required by Windows MSOpusDecoder MFT */
                uint8_t opus_head[19] = {
                    'O', 'p', 'u', 's', 'H', 'e', 'a', 'd',
                    0x01u,
                    (uint8_t)((channels > 0u && channels <= 255u) ? channels : 2u),
                    0x00u, 0x00u, /* pre-skip = 0 (LE) */
                    (uint8_t)(freq & 0xffu),
                    (uint8_t)((freq >> 8) & 0xffu),
                    (uint8_t)((freq >> 16) & 0xffu),
                    (uint8_t)((freq >> 24) & 0xffu),
                    0x00u, 0x00u, /* output gain = 0 (LE) */
                    0x00u,        /* mapping family = 0 */
                };
                if (SUCCEEDED(IMFMediaType_SetBlob(in_mt, &MF_MT_USER_DATA, opus_head, (UINT32)sizeof(opus_head)))) {
                    in_ok = SUCCEEDED(IMFTransform_SetInputType(mft, 0u, in_mt, 0u));
                    if (!in_ok) {
                        (void)IMFMediaType_DeleteItem(in_mt, &MF_MT_USER_DATA);
                    }
                }
            }
            if (!in_ok) {
                in_ok = SUCCEEDED(IMFTransform_SetInputType(mft, 0u, in_mt, 0u));
            }
            IMFMediaType_Release(in_mt);
        }

        bool out_ok = false;
        if (in_ok) {
            out_ok = rs_opus_mft_select_output(
                &o->api, mft, encoder, channels, freq, &chosen_float, &chosen_ch);
        }

        if (out_ok && SUCCEEDED(IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0))) {
            chosen = mft;
        } else {
            IMFTransform_Release(mft);
        }
    }
    for (UINT32 i = 0u; i < count; ++i) {
        IMFActivate_Release(acts[i]);
    }
    CoTaskMemFree(acts);
    if (chosen == nullptr) {
        rs_win_mf_audio_unload(&o->api);
        return false;
    }
    o->mft = chosen;
    o->channels = channels;
    o->freq = freq;
    o->out_float = chosen_float;
    o->out_channels = chosen_ch;
    return true;
}

static bool rs_opus_mft_push(
    rs_win_opus_mft_t *o,
    const uint8_t *in_bytes,
    size_t in_len,
    bool *out_not_accepting) {
    if (out_not_accepting != nullptr) *out_not_accepting = false;
    if (o->mft == nullptr || in_bytes == nullptr || in_len == 0u || in_len > (size_t)UINT32_MAX) {
        return false;
    }
    IMFSample *in_samp = nullptr;
    IMFMediaBuffer *in_buf = nullptr;
    if (FAILED(o->api.pMFCreateSample(&in_samp)) ||
        FAILED(o->api.pMFCreateMemoryBuffer((DWORD)in_len, &in_buf))) {
        if (in_buf != nullptr) IMFMediaBuffer_Release(in_buf);
        if (in_samp != nullptr) IMFSample_Release(in_samp);
        return false;
    }
    BYTE *dst_p = nullptr;
    HRESULT hr_in = E_FAIL;
    if (SUCCEEDED(IMFMediaBuffer_Lock(in_buf, &dst_p, nullptr, nullptr)) && dst_p != nullptr) {
        memcpy(dst_p, in_bytes, in_len);
        (void)IMFMediaBuffer_Unlock(in_buf);
        if (SUCCEEDED(IMFMediaBuffer_SetCurrentLength(in_buf, (DWORD)in_len)) &&
            SUCCEEDED(IMFSample_AddBuffer(in_samp, in_buf))) {
            hr_in = IMFTransform_ProcessInput(o->mft, 0u, in_samp, 0u);
        }
    }
    IMFMediaBuffer_Release(in_buf);
    IMFSample_Release(in_samp);
    if (hr_in == MF_E_NOTACCEPTING && out_not_accepting != nullptr) {
        *out_not_accepting = true;
    }
    return SUCCEEDED(hr_in);
}

static bool rs_opus_mft_pull(
    rs_win_opus_mft_t *o,
    bool encoder,
    bool single_packet,
    uint8_t *out_bytes,
    size_t out_cap,
    size_t *out_len) {
    *out_len = 0u;
    if (o->mft == nullptr || out_bytes == nullptr || out_cap == 0u) return false;

    size_t total = 0u;
    for (int round = 0; round < 8; ++round) {
        MFT_OUTPUT_STREAM_INFO osi = { 0 };
        if (FAILED(IMFTransform_GetOutputStreamInfo(o->mft, 0u, &osi))) break;

        IMFSample *out_samp = nullptr;
        IMFMediaBuffer *out_buf = nullptr;
        if ((osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) == 0u) {
            DWORD sz = (osi.cbSize > 16384u) ? osi.cbSize : 16384u;
            if (FAILED(o->api.pMFCreateSample(&out_samp)) ||
                FAILED(o->api.pMFCreateMemoryBuffer(sz, &out_buf)) ||
                FAILED(IMFSample_AddBuffer(out_samp, out_buf))) {
                if (out_buf != nullptr) IMFMediaBuffer_Release(out_buf);
                if (out_samp != nullptr) IMFSample_Release(out_samp);
                break;
            }
        }
        MFT_OUTPUT_DATA_BUFFER odb = { .dwStreamID = 0u, .pSample = out_samp };
        DWORD status = 0u;
        HRESULT hr = IMFTransform_ProcessOutput(o->mft, 0u, 1u, &odb, &status);
        if (odb.pEvents != nullptr) IMFCollection_Release(odb.pEvents);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (odb.pSample != nullptr && odb.pSample != out_samp) IMFSample_Release(odb.pSample);
            if (out_buf != nullptr) IMFMediaBuffer_Release(out_buf);
            if (out_samp != nullptr) IMFSample_Release(out_samp);
            bool nf = o->out_float;
            uint32_t nch = o->out_channels;
            if (!rs_opus_mft_select_output(
                    &o->api, o->mft, encoder, o->channels, o->freq, &nf, &nch)) {
                break;
            }
            o->out_float = nf;
            o->out_channels = nch;
            continue;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(hr) || odb.pSample == nullptr) {
            if (odb.pSample != nullptr && odb.pSample != out_samp) IMFSample_Release(odb.pSample);
            if (out_buf != nullptr) IMFMediaBuffer_Release(out_buf);
            if (out_samp != nullptr) IMFSample_Release(out_samp);
            break;
        }

        IMFMediaBuffer *contig = nullptr;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(odb.pSample, &contig)) && contig != nullptr) {
            BYTE *p = nullptr;
            DWORD plen = 0u;
            if (SUCCEEDED(IMFMediaBuffer_Lock(contig, &p, nullptr, &plen)) && p != nullptr) {
                if (plen > 0u && (size_t)plen <= out_cap - total) {
                    memcpy(out_bytes + total, p, plen);
                    total += (size_t)plen;
                }
                (void)IMFMediaBuffer_Unlock(contig);
            }
            IMFMediaBuffer_Release(contig);
        }
        if (odb.pSample != out_samp) IMFSample_Release(odb.pSample);
        if (out_buf != nullptr) IMFMediaBuffer_Release(out_buf);
        if (out_samp != nullptr) IMFSample_Release(out_samp);
        if (single_packet && total > 0u) break;
    }
    *out_len = total;
    return total > 0u;
}

static bool rs_opus_mft_transform(
    rs_win_opus_mft_t *o,
    const uint8_t *in_bytes,
    size_t in_len,
    uint8_t *out_bytes,
    size_t out_cap,
    size_t *out_len) {
    *out_len = 0u;
    if (o->mft == nullptr || in_bytes == nullptr || in_len == 0u || in_len > (size_t)UINT32_MAX) {
        return false;
    }
    bool not_accepting = false;
    bool pushed = rs_opus_mft_push(o, in_bytes, in_len, &not_accepting);
    size_t total = 0u;
    if (!pushed && not_accepting) {
        (void)rs_opus_mft_pull(o, false, false, out_bytes, out_cap, &total);
        not_accepting = false;
        pushed = rs_opus_mft_push(o, in_bytes, in_len, &not_accepting);
    }
    if (!pushed) {
        *out_len = total;
        return total > 0u;
    }
    if (total < out_cap) {
        size_t more = 0u;
        (void)rs_opus_mft_pull(o, false, false, out_bytes + total, out_cap - total, &more);
        total += more;
    }
    *out_len = total;
    return total > 0u;
}

static void rs_inspect_wave_format(const WAVEFORMATEX *wf, bool *out_float, uint32_t *out_ch) {
    *out_float = false;
    *out_ch = wf->nChannels;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        *out_float = true;
    } else if (wf->wFormatTag == 0xFFFEu && wf->cbSize >= 22u) {
        const WAVEFORMATEXTENSIBLE *wfe = (const WAVEFORMATEXTENSIBLE *)wf;
        if (memcmp(&wfe->SubFormat, &k_subfmt_ieee_float, sizeof(GUID)) == 0) {
            *out_float = true;
        }
    }
}

static bool rs_validate_mix_format(
    const WAVEFORMATEX *mix,
    uint32_t expected_freq,
    bool *out_float,
    uint32_t *out_ch) {
    rs_inspect_wave_format(mix, out_float, out_ch);
    if (!*out_float && mix->wFormatTag != WAVE_FORMAT_PCM &&
        !(mix->wFormatTag == 0xFFFEu && mix->cbSize >= 22u &&
          memcmp(&((const WAVEFORMATEXTENSIBLE *)mix)->SubFormat, &k_subfmt_pcm, sizeof(GUID)) == 0)) {
        return false;
    }
    if (*out_ch < 1u || *out_ch > RS_AUDIO_MAX_VOL_CHANNELS) return false;
    if (mix->nSamplesPerSec != expected_freq) return false;
    if (*out_float ? (mix->wBitsPerSample != 32u) : (mix->wBitsPerSample != 16u)) return false;
    return true;
}

static int16_t rs_aud_read_s16(const uint8_t *base, size_t idx) {
    int16_t v = 0;
    memcpy(&v, base + idx * sizeof(v), sizeof(v));
    return v;
}

static void rs_aud_write_s16(uint8_t *base, size_t idx, int16_t v) {
    memcpy(base + idx * sizeof(v), &v, sizeof(v));
}

static float rs_aud_read_f32(const uint8_t *base, size_t idx) {
    float v = 0.0f;
    memcpy(&v, base + idx * sizeof(v), sizeof(v));
    return v;
}

static void rs_aud_write_f32(uint8_t *base, size_t idx, float v) {
    memcpy(base + idx * sizeof(v), &v, sizeof(v));
}

static void rs_aud_s16_to_f32(
    const uint8_t *src_bytes,
    size_t frames,
    uint32_t src_ch,
    uint8_t *dst_bytes,
    uint32_t dst_ch) {
    if (src_ch == 0u || src_ch > RS_AUDIO_MAX_VOL_CHANNELS ||
        dst_ch == 0u || dst_ch > RS_AUDIO_MAX_VOL_CHANNELS) {
        return;
    }
    if (((uintptr_t)src_bytes & (alignof(int16_t) - 1u)) == 0u &&
        ((uintptr_t)dst_bytes & (alignof(float) - 1u)) == 0u) {
        (void)rs_audio_pcm_s16_to_f32(
            (const int16_t *)(const void *)src_bytes, frames, src_ch,
            (float *)(void *)dst_bytes, dst_ch);
        return;
    }
    int16_t sbuf[256u * RS_AUDIO_MAX_VOL_CHANNELS];
    float dbuf[256u * RS_AUDIO_MAX_VOL_CHANNELS];
    size_t done = 0u;
    while (done < frames) {
        size_t n = frames - done;
        if (n > 256u) n = 256u;
        memcpy(sbuf, src_bytes + done * (size_t)src_ch * sizeof(int16_t),
               n * (size_t)src_ch * sizeof(int16_t));
        (void)rs_audio_pcm_s16_to_f32(sbuf, n, src_ch, dbuf, dst_ch);
        memcpy(dst_bytes + done * (size_t)dst_ch * sizeof(float), dbuf,
               n * (size_t)dst_ch * sizeof(float));
        done += n;
    }
}

static void rs_aud_f32_to_s16(
    const uint8_t *src_bytes,
    size_t frames,
    uint32_t src_ch,
    uint8_t *dst_bytes,
    uint32_t dst_ch) {
    if (src_ch == 0u || src_ch > RS_AUDIO_MAX_VOL_CHANNELS ||
        dst_ch == 0u || dst_ch > RS_AUDIO_MAX_VOL_CHANNELS) {
        return;
    }
    if (((uintptr_t)src_bytes & (alignof(float) - 1u)) == 0u &&
        ((uintptr_t)dst_bytes & (alignof(int16_t) - 1u)) == 0u) {
        (void)rs_audio_pcm_f32_to_s16(
            (const float *)(const void *)src_bytes, frames, src_ch,
            (int16_t *)(void *)dst_bytes, dst_ch);
        return;
    }
    float sbuf[256u * RS_AUDIO_MAX_VOL_CHANNELS];
    int16_t dbuf[256u * RS_AUDIO_MAX_VOL_CHANNELS];
    size_t done = 0u;
    while (done < frames) {
        size_t n = frames - done;
        if (n > 256u) n = 256u;
        memcpy(sbuf, src_bytes + done * (size_t)src_ch * sizeof(float),
               n * (size_t)src_ch * sizeof(float));
        (void)rs_audio_pcm_f32_to_s16(sbuf, n, src_ch, dbuf, dst_ch);
        memcpy(dst_bytes + done * (size_t)dst_ch * sizeof(int16_t), dbuf,
               n * (size_t)dst_ch * sizeof(int16_t));
        done += n;
    }
}

enum { RS_AUDIO_OUT_RETRY_MS = 1000 };

typedef struct {
    proven_allocator_t   alloc;
    IMMDeviceEnumerator *enumerator;
    IMMDevice           *device;
    IAudioClient        *client;
    IAudioRenderClient  *render;
    ISimpleAudioVolume  *vol;
    bool                 active;
    uint16_t             mode;
    uint32_t             channels;
    uint32_t             frequency;
    bool                 use_float;
    uint32_t             dev_channels;
    UINT32               buf_frames;
    rs_audio_out_queue_t queue;
    uint32_t             want_channels, want_frequency;   /* playing since START; 0: stopped */
    ULONGLONG            retry_at;                        /* GetTickCount64 of the next try after the device was lost */
    float                cached_vol;
    bool                 cached_mute;
    rs_win_opus_mft_t    opus_dec;
    uint8_t             *scratch;
    size_t               scratch_cap;
} rs_audio_out_impl_t;

void rs_win_audio_out_init(rs_win_audio_out_t *out, proven_allocator_t alloc) {
    if (out == nullptr) return;
    out->impl = nullptr;
    if (!proven_alloc_is_valid(alloc)) return;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_audio_out_impl_t), 8u);
    if (!proven_is_ok(m.err)) return;
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)m.value.ptr;
    memset(im, 0, sizeof(*im));
    im->alloc = alloc;
    im->mode = RS_SPICE_AUDIO_DATA_MODE_RAW;
    im->cached_vol = 1.0f;
    out->impl = im;
}

static void rs_audio_out_close(rs_audio_out_impl_t *im) {
    if (im->client != nullptr) (void)IAudioClient_Stop(im->client);
    if (im->vol != nullptr) { ISimpleAudioVolume_Release(im->vol); im->vol = nullptr; }
    if (im->render != nullptr) { IAudioRenderClient_Release(im->render); im->render = nullptr; }
    if (im->client != nullptr) { IAudioClient_Release(im->client); im->client = nullptr; }
    if (im->device != nullptr) { IMMDevice_Release(im->device); im->device = nullptr; }
    if (im->enumerator != nullptr) { IMMDeviceEnumerator_Release(im->enumerator); im->enumerator = nullptr; }
    rs_opus_mft_close(&im->opus_dec);
    im->active = false;
    im->channels = 0u;
    im->frequency = 0u;
    im->buf_frames = 0u;
}

void rs_win_audio_out_stop(rs_win_audio_out_t *out) {
    if (out == nullptr || out->impl == nullptr) return;
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    rs_audio_out_close(im);
    im->want_channels = 0u;
    im->want_frequency = 0u;
}

void rs_win_audio_out_destroy(rs_win_audio_out_t *out) {
    if (out == nullptr || out->impl == nullptr) return;
    rs_win_audio_out_stop(out);
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    if (im->scratch != nullptr) {
        im->alloc.free_fn(im->alloc.ctx, im->scratch);
        im->scratch = nullptr;
    }
    im->alloc.free_fn(im->alloc.ctx, im);
    out->impl = nullptr;
}

bool rs_win_audio_out_start(
    rs_win_audio_out_t *out,
    uint32_t channels,
    uint32_t frequency,
    uint16_t mode) {
    if (out == nullptr || out->impl == nullptr ||
        channels == 0u || channels > RS_AUDIO_MAX_CHANNELS ||
        frequency < RS_AUDIO_MIN_FREQ || frequency > RS_AUDIO_MAX_FREQ) {
        return false;
    }
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    im->mode = mode;
    UINT32 pad = 0u;
    if (im->active && im->channels == channels && im->frequency == frequency &&
        SUCCEEDED(IAudioClient_GetCurrentPadding(im->client, &pad))) {   /* fails when the device is gone */
        return true;
    }
    rs_audio_out_close(im);
    im->want_channels = channels;
    im->want_frequency = frequency;
    im->retry_at = GetTickCount64() + RS_AUDIO_OUT_RETRY_MS;

    HRESULT hr = CoCreateInstance(
        &k_clsid_mmdev_enum, nullptr, CLSCTX_ALL, &k_iid_mmdev_enum, (void **)&im->enumerator);
    if (FAILED(hr) || im->enumerator == nullptr) goto fail;

    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(im->enumerator, eRender, eConsole, &im->device);
    if (FAILED(hr) || im->device == nullptr) goto fail;

    hr = IMMDevice_Activate(im->device, &k_iid_audio_client, CLSCTX_ALL, nullptr, (void **)&im->client);
    if (FAILED(hr) || im->client == nullptr) goto fail;

    WAVEFORMATEX wfx = {
        .wFormatTag = WAVE_FORMAT_PCM,
        .nChannels = (WORD)channels,
        .nSamplesPerSec = frequency,
        .wBitsPerSample = 16,
        .nBlockAlign = (WORD)(channels * 2u),
        .nAvgBytesPerSec = frequency * channels * 2u,
    };
    bool use_float = false;
    uint32_t dev_ch = channels;
    hr = IAudioClient_Initialize(
        im->client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        (REFERENCE_TIME)RS_AUDIO_OUT_BUFFER_MS * 10000,
        0,
        &wfx,
        nullptr);
    if (FAILED(hr)) {
        WAVEFORMATEX *mix = nullptr;
        hr = IAudioClient_GetMixFormat(im->client, &mix);
        if (FAILED(hr) || mix == nullptr) goto fail;
        if (!rs_validate_mix_format(mix, frequency, &use_float, &dev_ch)) {
            CoTaskMemFree(mix);
            goto fail;
        }
        hr = IAudioClient_Initialize(
            im->client, AUDCLNT_SHAREMODE_SHARED, 0u, (REFERENCE_TIME)RS_AUDIO_OUT_BUFFER_MS * 10000, 0, mix, nullptr);
        CoTaskMemFree(mix);
        if (FAILED(hr)) goto fail;
    }

    if (FAILED(IAudioClient_GetBufferSize(im->client, &im->buf_frames)) || im->buf_frames == 0u) {
        goto fail;
    }
    if (FAILED(IAudioClient_GetService(im->client, &k_iid_audio_render, (void **)&im->render)) ||
        im->render == nullptr) {
        goto fail;
    }
    if (SUCCEEDED(IAudioClient_GetService(im->client, &k_iid_simple_vol, (void **)&im->vol)) &&
        im->vol != nullptr) {
        (void)ISimpleAudioVolume_SetMasterVolume(im->vol, im->cached_vol, nullptr);
        (void)ISimpleAudioVolume_SetMute(im->vol, im->cached_mute ? TRUE : FALSE, nullptr);
    }
    if (FAILED(IAudioClient_Start(im->client))) goto fail;

    im->queue = (rs_audio_out_queue_t){ 0 };
    im->active = true;
    im->channels = channels;
    im->frequency = frequency;
    im->use_float = use_float;
    im->dev_channels = dev_ch;
    return true;

fail:
    rs_audio_out_close(im);
    return false;
}

void rs_win_audio_out_set_mode(rs_win_audio_out_t *out, uint16_t mode) {
    if (out == nullptr || out->impl == nullptr) return;
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    im->mode = mode;
}

void rs_win_audio_out_set_volume(rs_win_audio_out_t *out, float level) {
    if (out == nullptr || out->impl == nullptr || !isfinite(level)) return;
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    if (level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;
    im->cached_vol = level;
    if (im->vol != nullptr) {
        (void)ISimpleAudioVolume_SetMasterVolume(im->vol, level, nullptr);
    }
}

void rs_win_audio_out_set_mute(rs_win_audio_out_t *out, bool muted) {
    if (out == nullptr || out->impl == nullptr) return;
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    im->cached_mute = muted;
    if (im->vol != nullptr) {
        (void)ISimpleAudioVolume_SetMute(im->vol, muted ? TRUE : FALSE, nullptr);
    }
}

static bool rs_ensure_scratch(proven_allocator_t alloc, uint8_t **buf, size_t *cap, size_t need) {
    if (*buf != nullptr && *cap >= need) return true;
    size_t ncap = (need < 65536u) ? 65536u : need;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, ncap, 16u);
    if (!proven_is_ok(m.err)) return false;
    if (*buf != nullptr) alloc.free_fn(alloc.ctx, *buf);
    *buf = (uint8_t *)m.value.ptr;
    *cap = ncap;
    return true;
}

void rs_win_audio_out_write(
    rs_win_audio_out_t *out,
    uint16_t mode,
    proven_mem_view_t payload) {
    if (out == nullptr || out->impl == nullptr || payload.ptr == nullptr || payload.size == 0u) {
        return;
    }
    if (mode != RS_SPICE_AUDIO_DATA_MODE_RAW && mode != RS_SPICE_AUDIO_DATA_MODE_OPUS) {
        return;
    }
    rs_audio_out_impl_t *im = (rs_audio_out_impl_t *)out->impl;
    if (!im->active) {
        /* No device at START, or it went away (unplugged, another default): try again now and then. */
        if (im->want_channels == 0u || GetTickCount64() < im->retry_at) return;
        if (!rs_win_audio_out_start(out, im->want_channels, im->want_frequency, mode)) return;
        rs_win_log_append_utf8("INFO", "[Playback] Sound output opened again");
    }

    const uint8_t *pcm_ptr = payload.ptr;
    size_t pcm_len = payload.size;
    bool decoded_float = false;
    uint32_t src_ch = im->channels;

    if (mode == RS_SPICE_AUDIO_DATA_MODE_OPUS) {
        if (!rs_opus_mft_open(&im->opus_dec, false, im->channels, im->frequency)) {
            return;
        }
        if (!rs_ensure_scratch(im->alloc, &im->scratch, &im->scratch_cap, 131072u)) {
            return;
        }
        size_t out_n = 0u;
        if (!rs_opus_mft_transform(
                &im->opus_dec, payload.ptr, payload.size,
                im->scratch, im->scratch_cap, &out_n)) {
            return;
        }
        pcm_ptr = im->scratch;
        pcm_len = out_n;
        decoded_float = im->opus_dec.out_float;
        src_ch = im->opus_dec.out_channels;
    }

    size_t bps = decoded_float ? sizeof(float) : sizeof(int16_t);
    size_t frame_bytes = (size_t)src_ch * bps;
    if (frame_bytes == 0u || pcm_len < frame_bytes) return;
    size_t total_frames = pcm_len / frame_bytes;

    UINT32 pad = 0u;
    if (FAILED(IAudioClient_GetCurrentPadding(im->client, &pad))) {
        rs_win_log_append_utf8("INFO", "[Playback] The sound output is gone; trying to open the default one");
        rs_audio_out_close(im);
        im->retry_at = 0u;
        return;
    }
    rs_audio_out_plan_t plan = rs_audio_plan_out(&im->queue, pad, im->buf_frames, im->frequency, total_frames);
    if (plan.silence > 0u) {
        BYTE *quiet = nullptr;
        if (SUCCEEDED(IAudioRenderClient_GetBuffer(im->render, plan.silence, &quiet))) {
            (void)IAudioRenderClient_ReleaseBuffer(im->render, plan.silence, AUDCLNT_BUFFERFLAGS_SILENT);
        }
    }
    if (plan.frames > 0u) {
        UINT32 to_write = plan.frames;
        BYTE *dst = nullptr;
        if (FAILED(IAudioRenderClient_GetBuffer(im->render, to_write, &dst)) || dst == nullptr) return;
        if (im->use_float && !decoded_float) {
            rs_aud_s16_to_f32(
                pcm_ptr, to_write, src_ch, dst, im->dev_channels);
        } else if (!im->use_float && decoded_float) {
            rs_aud_f32_to_s16(
                pcm_ptr, to_write, src_ch, dst, im->dev_channels);
        } else if (src_ch == im->dev_channels) {
            memcpy(dst, pcm_ptr, (size_t)to_write * frame_bytes);
        } else {
            for (size_t f = 0u; f < to_write; ++f) {
                for (uint32_t c = 0u; c < im->dev_channels; ++c) {
                    uint32_t sc = (c < src_ch) ? c : 0u;
                    if (decoded_float) {
                        rs_aud_write_f32(
                            dst, f * im->dev_channels + c,
                            rs_aud_read_f32(pcm_ptr, f * src_ch + sc));
                    } else {
                        rs_aud_write_s16(
                            dst, f * im->dev_channels + c,
                            rs_aud_read_s16(pcm_ptr, f * src_ch + sc));
                    }
                }
            }
        }
        (void)IAudioRenderClient_ReleaseBuffer(im->render, to_write, 0u);
    }
}

typedef struct {
    proven_allocator_t    alloc;
    IMMDeviceEnumerator  *enumerator;
    IMMDevice            *device;
    IAudioClient         *client;
    IAudioCaptureClient  *capture;
    bool                  active;
    bool                  muted;
    uint16_t              mode;
    uint32_t              channels;
    uint32_t              frequency;
    bool                  use_float;
    uint32_t              dev_channels;
    rs_win_opus_mft_t     opus_enc;
    int16_t              *ring;
    size_t                ring_frames;
    size_t                ring_cap_frames;
} rs_audio_in_impl_t;

void rs_win_audio_in_init(rs_win_audio_in_t *in, proven_allocator_t alloc) {
    if (in == nullptr) return;
    in->impl = nullptr;
    if (!proven_alloc_is_valid(alloc)) return;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(rs_audio_in_impl_t), 8u);
    if (!proven_is_ok(m.err)) return;
    rs_audio_in_impl_t *im = (rs_audio_in_impl_t *)m.value.ptr;
    memset(im, 0, sizeof(*im));
    im->alloc = alloc;
    im->mode = RS_SPICE_AUDIO_DATA_MODE_RAW;
    in->impl = im;
}

void rs_win_audio_in_stop(rs_win_audio_in_t *in) {
    if (in == nullptr || in->impl == nullptr) return;
    rs_audio_in_impl_t *im = (rs_audio_in_impl_t *)in->impl;
    if (im->client != nullptr) (void)IAudioClient_Stop(im->client);
    if (im->capture != nullptr) { IAudioCaptureClient_Release(im->capture); im->capture = nullptr; }
    if (im->client != nullptr) { IAudioClient_Release(im->client); im->client = nullptr; }
    if (im->device != nullptr) { IMMDevice_Release(im->device); im->device = nullptr; }
    if (im->enumerator != nullptr) { IMMDeviceEnumerator_Release(im->enumerator); im->enumerator = nullptr; }
    rs_opus_mft_close(&im->opus_enc);
    im->active = false;
    im->ring_frames = 0u;
    im->channels = 0u;
    im->frequency = 0u;
}

void rs_win_audio_in_destroy(rs_win_audio_in_t *in) {
    if (in == nullptr || in->impl == nullptr) return;
    rs_win_audio_in_stop(in);
    rs_audio_in_impl_t *im = (rs_audio_in_impl_t *)in->impl;
    if (im->ring != nullptr) {
        im->alloc.free_fn(im->alloc.ctx, im->ring);
        im->ring = nullptr;
    }
    im->alloc.free_fn(im->alloc.ctx, im);
    in->impl = nullptr;
}

bool rs_win_audio_in_start(
    rs_win_audio_in_t *in,
    uint32_t channels,
    uint32_t frequency,
    bool try_opus,
    uint16_t *out_mode) {
    if (out_mode != nullptr) *out_mode = RS_SPICE_AUDIO_DATA_MODE_RAW;
    if (in == nullptr || in->impl == nullptr ||
        channels == 0u || channels > RS_AUDIO_MAX_CHANNELS ||
        frequency < RS_AUDIO_MIN_FREQ || frequency > RS_AUDIO_MAX_FREQ) {
        return false;
    }
    rs_win_audio_in_stop(in);
    rs_audio_in_impl_t *im = (rs_audio_in_impl_t *)in->impl;

    HRESULT hr = CoCreateInstance(
        &k_clsid_mmdev_enum, nullptr, CLSCTX_ALL, &k_iid_mmdev_enum, (void **)&im->enumerator);
    if (FAILED(hr) || im->enumerator == nullptr) goto fail;

    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(im->enumerator, eCapture, eConsole, &im->device);
    if (FAILED(hr) || im->device == nullptr) goto fail;

    hr = IMMDevice_Activate(im->device, &k_iid_audio_client, CLSCTX_ALL, nullptr, (void **)&im->client);
    if (FAILED(hr) || im->client == nullptr) goto fail;

    WAVEFORMATEX wfx = {
        .wFormatTag = WAVE_FORMAT_PCM,
        .nChannels = (WORD)channels,
        .nSamplesPerSec = frequency,
        .wBitsPerSample = 16,
        .nBlockAlign = (WORD)(channels * 2u),
        .nAvgBytesPerSec = frequency * channels * 2u,
    };
    bool use_float = false;
    uint32_t dev_ch = channels;
    hr = IAudioClient_Initialize(
        im->client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        1000000,
        0,
        &wfx,
        nullptr);
    if (FAILED(hr)) {
        WAVEFORMATEX *mix = nullptr;
        hr = IAudioClient_GetMixFormat(im->client, &mix);
        if (FAILED(hr) || mix == nullptr) goto fail;
        if (!rs_validate_mix_format(mix, frequency, &use_float, &dev_ch)) {
            CoTaskMemFree(mix);
            goto fail;
        }
        hr = IAudioClient_Initialize(
            im->client, AUDCLNT_SHAREMODE_SHARED, 0u, 1000000, 0, mix, nullptr);
        CoTaskMemFree(mix);
        if (FAILED(hr)) goto fail;
    }

    if (FAILED(IAudioClient_GetService(im->client, &k_iid_audio_capture, (void **)&im->capture)) ||
        im->capture == nullptr) {
        goto fail;
    }
    if (im->ring == nullptr) {
        im->ring_cap_frames = 48000u;
        proven_result_mem_mut_t rm = im->alloc.alloc_fn(
            im->alloc.ctx, im->ring_cap_frames * RS_AUDIO_MAX_CHANNELS * sizeof(int16_t), 16u);
        if (!proven_is_ok(rm.err)) goto fail;
        im->ring = (int16_t *)rm.value.ptr;
    }
    im->ring_frames = 0u;
    im->mode = (try_opus && rs_opus_mft_open(&im->opus_enc, true, channels, frequency))
        ? RS_SPICE_AUDIO_DATA_MODE_OPUS
        : RS_SPICE_AUDIO_DATA_MODE_RAW;
    if (FAILED(IAudioClient_Start(im->client))) goto fail;

    im->active = true;
    im->channels = channels;
    im->frequency = frequency;
    im->use_float = use_float;
    im->dev_channels = dev_ch;
    if (out_mode != nullptr) *out_mode = im->mode;
    return true;

fail:
    rs_win_audio_in_stop(in);
    return false;
}

void rs_win_audio_in_set_mute(rs_win_audio_in_t *in, bool muted) {
    if (in == nullptr || in->impl == nullptr) return;
    ((rs_audio_in_impl_t *)in->impl)->muted = muted;
}

bool rs_win_audio_in_read_packet(
    rs_win_audio_in_t *in,
    uint8_t *out_buf,
    size_t cap,
    size_t *out_len) {
    if (out_len != nullptr) *out_len = 0u;
    if (in == nullptr || in->impl == nullptr || out_buf == nullptr || out_len == nullptr) {
        return false;
    }
    rs_audio_in_impl_t *im = (rs_audio_in_impl_t *)in->impl;
    if (!im->active || im->capture == nullptr || im->ring == nullptr ||
        im->channels == 0u || im->frequency == 0u) {
        return false;
    }

    if (im->mode == RS_SPICE_AUDIO_DATA_MODE_OPUS) {
        size_t enc_len = 0u;
        if (rs_opus_mft_pull(&im->opus_enc, true, true, out_buf, cap, &enc_len) && enc_len > 0u) {
            *out_len = enc_len;
            return true;
        }
    }

    UINT32 pkt_frames = 0u;
    for (int cap_round = 0;
         cap_round < 32 &&
         SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(im->capture, &pkt_frames)) &&
         pkt_frames > 0u;
         ++cap_round) {
        BYTE *data = nullptr;
        UINT32 got = 0u;
        DWORD flags = 0u;
        if (FAILED(IAudioCaptureClient_GetBuffer(im->capture, &data, &got, &flags, nullptr, nullptr))) {
            break;
        }
        size_t space = im->ring_cap_frames - im->ring_frames;
        size_t take = ((size_t)got <= space) ? (size_t)got : space;
        if (take > 0u) {
            int16_t *dst = im->ring + im->ring_frames * (size_t)im->channels;
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0u || im->muted || data == nullptr) {
                memset(dst, 0, take * (size_t)im->channels * sizeof(int16_t));
            } else if (im->use_float) {
                rs_aud_f32_to_s16(
                    data, take, im->dev_channels, (uint8_t *)dst, im->channels);
            } else if (im->dev_channels == im->channels) {
                memcpy(dst, data, take * (size_t)im->channels * sizeof(int16_t));
            } else {
                for (size_t f = 0u; f < take; ++f) {
                    for (uint32_t c = 0u; c < im->channels; ++c) {
                        uint32_t sc = (c < im->dev_channels) ? c : 0u;
                        dst[f * (size_t)im->channels + c] =
                            rs_aud_read_s16(data, f * (size_t)im->dev_channels + sc);
                    }
                }
            }
            im->ring_frames += take;
        }
        (void)IAudioCaptureClient_ReleaseBuffer(im->capture, got);
    }

    size_t chunk_frames = (size_t)(im->frequency / 50u); /* 20ms */
    if (chunk_frames < 160u) chunk_frames = 160u;
    if (im->ring_frames < chunk_frames) return false;

    size_t pcm_bytes = chunk_frames * (size_t)im->channels * sizeof(int16_t);
    bool produced = false;
    bool consume = false;
    if (im->mode == RS_SPICE_AUDIO_DATA_MODE_OPUS) {
        bool not_accepting = false;
        if (rs_opus_mft_push(&im->opus_enc, (const uint8_t *)im->ring, pcm_bytes, &not_accepting)) {
            consume = true;
        }
        size_t enc_len = 0u;
        if (rs_opus_mft_pull(&im->opus_enc, true, true, out_buf, cap, &enc_len) && enc_len > 0u) {
            *out_len = enc_len;
            produced = true;
        }
    } else if (pcm_bytes <= cap) {
        memcpy(out_buf, im->ring, pcm_bytes);
        *out_len = pcm_bytes;
        produced = true;
        consume = true;
    }

    if (consume) {
        size_t rem_frames = im->ring_frames - chunk_frames;
        if (rem_frames > 0u) {
            memmove(
                im->ring,
                im->ring + chunk_frames * (size_t)im->channels,
                rem_frames * (size_t)im->channels * sizeof(int16_t));
        }
        im->ring_frames = rem_frames;
    }
    return produced;
}

#endif /* _WIN32 */
