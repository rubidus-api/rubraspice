/* SPDX-License-Identifier: MIT */
/* Recording on Windows (R6.7, D2): Media Foundation's sink writer, H.264 and AAC in MP4. The DLLs
 * are Windows' own and loaded from System32 at the first recording. */
#ifdef _WIN32
#define COBJMACROS
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>

#include "rs_cli_enc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The sink writer holds back the stream that is ahead: one thread writes in the order of time. */
const bool rs_cli_enc_two_threads = false;

typedef HRESULT (WINAPI *rs_mf_startup_fn)(ULONG version, DWORD flags);
typedef HRESULT (WINAPI *rs_mf_shutdown_fn)(void);
typedef HRESULT (WINAPI *rs_mf_type_fn)(IMFMediaType **out);
typedef HRESULT (WINAPI *rs_mf_sample_fn)(IMFSample **out);
typedef HRESULT (WINAPI *rs_mf_buffer_fn)(DWORD size, IMFMediaBuffer **out);
typedef HRESULT (WINAPI *rs_mf_attr_fn)(IMFAttributes **out, UINT32 n);
typedef HRESULT (WINAPI *rs_mf_writer_fn)(LPCWSTR url, IMFByteStream *bs, IMFAttributes *a, IMFSinkWriter **out);

struct rs_cli_enc {
    HMODULE           plat, rw;
    rs_mf_shutdown_fn stop;
    rs_mf_type_fn     mk_type;
    rs_mf_sample_fn   mk_sample;
    rs_mf_buffer_fn   mk_buffer;
    IMFSinkWriter    *w;
    DWORD             sv, sa;
    uint32_t          fps, rate;
    uint64_t          nv, na;      /* pictures and sound frames written */
    bool              com, mf;
    HRESULT           hr;          /* the first failure */
    volatile LONG     aborted;
};

static bool rs_enc_sym(HMODULE m, const char *name, void *fn) {
    FARPROC p = m != nullptr ? GetProcAddress(m, name) : nullptr;
    memcpy(fn, &p, sizeof(p));
    return p != nullptr;
}

static UINT64 rs_enc_pair(uint32_t hi, uint32_t lo) { return ((UINT64)hi << 32) | lo; }

static HRESULT rs_enc_video_types(rs_cli_enc_t *e, const rs_cli_enc_opts_t *o) {
    IMFMediaType *out = nullptr, *in = nullptr;
    /* About 0.12 bit a pixel: text stays readable. */
    uint64_t rate = (uint64_t)o->w * o->h * o->fps * 12u / 100u;
    if (rate < 1000000u) rate = 1000000u;
    if (rate > 40000000u) rate = 40000000u;
    HRESULT hr = e->mk_type(&out);
    if (SUCCEEDED(hr)) hr = e->mk_type(&in);
    IMFMediaType *both[2] = { out, in };
    for (size_t i = 0u; SUCCEEDED(hr) && i < 2u; ++i) {
        IMFMediaType *t = both[i];
        hr = IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, i == 0u ? &MFVideoFormat_H264 : &MFVideoFormat_NV12);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT64(t, &MF_MT_FRAME_SIZE, rs_enc_pair(o->w, o->h));
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT64(t, &MF_MT_FRAME_RATE, rs_enc_pair(o->fps, 1u));
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT64(t, &MF_MT_PIXEL_ASPECT_RATIO, rs_enc_pair(1u, 1u));
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    }
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(out, &MF_MT_AVG_BITRATE, (UINT32)rate);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(out, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(in, &MF_MT_DEFAULT_STRIDE, o->w);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_AddStream(e->w, out, &e->sv);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_SetInputMediaType(e->w, e->sv, in, nullptr);
    if (out != nullptr) IMFMediaType_Release(out);
    if (in != nullptr) IMFMediaType_Release(in);
    return hr;
}

static HRESULT rs_enc_audio_types(rs_cli_enc_t *e, const rs_cli_enc_opts_t *o) {
    IMFMediaType *out = nullptr, *in = nullptr;
    HRESULT hr = e->mk_type(&out);
    if (SUCCEEDED(hr)) hr = e->mk_type(&in);
    IMFMediaType *both[2] = { out, in };
    for (size_t i = 0u; SUCCEEDED(hr) && i < 2u; ++i) {
        IMFMediaType *t = both[i];
        hr = IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, i == 0u ? &MFAudioFormat_AAC : &MFAudioFormat_PCM);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_SAMPLES_PER_SECOND, o->rate);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, 2u);
        if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, i == 0u ? 20000u : o->rate * 4u);
    }
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(in, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4u);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(in, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_AddStream(e->w, out, &e->sa);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_SetInputMediaType(e->w, e->sa, in, nullptr);
    if (out != nullptr) IMFMediaType_Release(out);
    if (in != nullptr) IMFMediaType_Release(in);
    return hr;
}

rs_cli_enc_t *rs_cli_enc_open(const rs_cli_enc_opts_t *o, char *why, size_t cap) {
    rs_cli_enc_t *e = calloc(1u, sizeof(*e));
    if (e == nullptr) { snprintf(why, cap, "out of memory"); return nullptr; }
    e->fps = o->fps;
    e->rate = o->rate;
    e->com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    e->plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    e->rw = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    rs_mf_startup_fn start = nullptr;
    rs_mf_attr_fn mk_attr = nullptr;
    rs_mf_writer_fn mk_writer = nullptr;
    if (!rs_enc_sym(e->plat, "MFStartup", &start) || !rs_enc_sym(e->plat, "MFShutdown", &e->stop) ||
        !rs_enc_sym(e->plat, "MFCreateMediaType", &e->mk_type) || !rs_enc_sym(e->plat, "MFCreateSample", &e->mk_sample) ||
        !rs_enc_sym(e->plat, "MFCreateMemoryBuffer", &e->mk_buffer) || !rs_enc_sym(e->plat, "MFCreateAttributes", &mk_attr) ||
        !rs_enc_sym(e->rw, "MFCreateSinkWriterFromURL", &mk_writer)) {
        snprintf(why, cap, "recording needs Media Foundation, which this Windows does not have (N editions: the Media Feature Pack)");
        rs_cli_enc_free(e);
        return nullptr;
    }
    const char *step = "Media Foundation";
    wchar_t *path = nullptr;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, o->path, -1, nullptr, 0);
    if (n > 0) path = calloc((size_t)n, sizeof(*path));
    HRESULT hr = path != nullptr && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, o->path, -1, path, n) > 0 ? S_OK : E_INVALIDARG;
    if (SUCCEEDED(hr)) hr = start(MF_VERSION, MFSTARTUP_NOSOCKET);
    e->mf = SUCCEEDED(hr);
    IMFAttributes *a = nullptr;
    if (SUCCEEDED(hr)) hr = mk_attr(&a, 1u);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetGUID(a, &MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4);
    if (SUCCEEDED(hr)) { step = "the MP4 file"; hr = mk_writer(path, nullptr, a, &e->w); }
    if (a != nullptr) IMFAttributes_Release(a);
    free(path);
    if (SUCCEEDED(hr)) { step = "the H.264 encoder"; hr = rs_enc_video_types(e, o); }
    if (SUCCEEDED(hr) && o->rate != 0u) { step = "the AAC encoder"; hr = rs_enc_audio_types(e, o); }
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_BeginWriting(e->w);
    if (FAILED(hr)) {
        snprintf(why, cap, "%s did not start (0x%08lx)", step, (unsigned long)hr);
        rs_cli_enc_free(e);
        return nullptr;
    }
    return e;
}

const char *rs_cli_enc_codec(const rs_cli_enc_t *e) { (void)e; return "h264 (Media Foundation)"; }

static bool rs_enc_sample(rs_cli_enc_t *e, DWORD stream, const uint8_t *p, size_t size, LONGLONG t, LONGLONG dur) {
    if (InterlockedCompareExchange(&e->aborted, 0, 0) != 0) return false;
    IMFMediaBuffer *b = nullptr;
    IMFSample *s = nullptr;
    BYTE *dst = nullptr;
    HRESULT hr = e->mk_buffer((DWORD)size, &b);
    if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(b, &dst, nullptr, nullptr);
    if (SUCCEEDED(hr)) {
        memcpy(dst, p, size);
        (void)IMFMediaBuffer_Unlock(b);
        hr = IMFMediaBuffer_SetCurrentLength(b, (DWORD)size);
    }
    if (SUCCEEDED(hr)) hr = e->mk_sample(&s);
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(s, b);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleTime(s, t);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleDuration(s, dur);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_WriteSample(e->w, stream, s);
    if (s != nullptr) IMFSample_Release(s);
    if (b != nullptr) IMFMediaBuffer_Release(b);
    if (FAILED(hr) && SUCCEEDED(e->hr)) e->hr = hr;
    return SUCCEEDED(hr);
}

static LONGLONG rs_enc_time(uint64_t n, uint32_t per_s) { return (LONGLONG)(n / per_s * 10000000u + n % per_s * 10000000u / per_s); }

bool rs_cli_enc_video(rs_cli_enc_t *e, const uint8_t *nv12, size_t size) {
    LONGLONG t = rs_enc_time(e->nv, e->fps);
    ++e->nv;
    return rs_enc_sample(e, e->sv, nv12, size, t, rs_enc_time(e->nv, e->fps) - t);
}

bool rs_cli_enc_audio(rs_cli_enc_t *e, const uint8_t *pcm, size_t size) {
    LONGLONG t = rs_enc_time(e->na, e->rate);
    e->na += size / 4u;
    return rs_enc_sample(e, e->sa, pcm, size, t, rs_enc_time(e->na, e->rate) - t);
}

void rs_cli_enc_end(rs_cli_enc_t *e, bool video) {
    if (e->w != nullptr && (video || e->rate != 0u)) (void)IMFSinkWriter_NotifyEndOfSegment(e->w, video ? e->sv : e->sa);
}

void rs_cli_enc_abort(rs_cli_enc_t *e) { InterlockedExchange(&e->aborted, 1); }

bool rs_cli_enc_close(rs_cli_enc_t *e, char *why, size_t cap) {
    HRESULT hr = e->hr;
    if (SUCCEEDED(hr) && InterlockedCompareExchange(&e->aborted, 0, 0) == 0) hr = IMFSinkWriter_Finalize(e->w);
    if (SUCCEEDED(hr)) return true;
    snprintf(why, cap, "Media Foundation failed (0x%08lx)", (unsigned long)hr);
    return false;
}

void rs_cli_enc_free(rs_cli_enc_t *e) {
    if (e == nullptr) return;
    if (e->w != nullptr) IMFSinkWriter_Release(e->w);
    if (e->mf) (void)e->stop();
    if (e->rw != nullptr) FreeLibrary(e->rw);
    if (e->plat != nullptr) FreeLibrary(e->plat);
    if (e->com) CoUninitialize();
    free(e);
}

#endif /* _WIN32 */
