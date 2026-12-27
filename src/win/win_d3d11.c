/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

#include "win_d3d11.h"
#include "rs_inputs.h"
#include "rs_video.h"

#include "proven/alloc_check.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

/* Local IID copies avoid adding static -ld3d11 / -ldxgi import dependencies. */
static const GUID rs_iid_IDXGIDevice = {
    0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c }
};
static const GUID rs_iid_IDXGIAdapter = {
    0x2411e7e1, 0x12ac, 0x4ccf, { 0xbd, 0x14, 0x97, 0x98, 0xe8, 0x53, 0x4d, 0xc0 }
};
static const GUID rs_iid_IDXGIFactory = {
    0x7b7166ec, 0x21c7, 0x44ae, { 0xb2, 0x1a, 0xc9, 0xae, 0x32, 0x1a, 0xe3, 0x69 }
};
static const GUID rs_iid_IDXGIFactory2 = {
    0x50c83a1c, 0xe072, 0x4c48, { 0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0 }
};
static const GUID rs_iid_ID3D11Texture2D = {
    0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c }
};

typedef HRESULT (WINAPI *rs_d3d11_create_device_fn)(
    IDXGIAdapter *pAdapter,
    D3D_DRIVER_TYPE DriverType,
    HMODULE Software,
    UINT Flags,
    const D3D_FEATURE_LEVEL *pFeatureLevels,
    UINT FeatureLevels,
    UINT SDKVersion,
    ID3D11Device **ppDevice,
    D3D_FEATURE_LEVEL *pFeatureLevel,
    ID3D11DeviceContext **ppImmediateContext);

typedef HRESULT (WINAPI *rs_d3d_compile_fn)(
    LPCVOID pSrcData,
    SIZE_T SrcDataSize,
    LPCSTR pSourceName,
    const D3D_SHADER_MACRO *pDefines,
    ID3DInclude *pInclude,
    LPCSTR pEntrypoint,
    LPCSTR pTarget,
    UINT Flags1,
    UINT Flags2,
    ID3DBlob **ppCode,
    ID3DBlob **ppErrorMsgs);

typedef struct {
    bool                     attempted;
    bool                     ok;
    HMODULE                  d3d11_dll;
    HMODULE                  d3dcompiler_dll;
    rs_d3d11_create_device_fn D3D11CreateDevice;
    rs_d3d_compile_fn        D3DCompile;
} rs_d3d_api_t;

static rs_d3d_api_t g_d3d_api = { 0 };
static SRWLOCK g_d3d_api_lock = SRWLOCK_INIT;

static bool rs_ensure_d3d_api(void) {
    AcquireSRWLockShared(&g_d3d_api_lock);
    bool done = g_d3d_api.attempted;
    bool ok = g_d3d_api.ok;
    ReleaseSRWLockShared(&g_d3d_api_lock);
    if (done) return ok;

    AcquireSRWLockExclusive(&g_d3d_api_lock);
    if (g_d3d_api.attempted) {
        ok = g_d3d_api.ok;
        ReleaseSRWLockExclusive(&g_d3d_api_lock);
        return ok;
    }

    HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE d3dc = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (d3d11 != nullptr && d3dc != nullptr) {
        union { FARPROC fp; rs_d3d11_create_device_fn fn; } f1 = {
            .fp = GetProcAddress(d3d11, "D3D11CreateDevice")
        };
        union { FARPROC fp; rs_d3d_compile_fn fn; } f2 = {
            .fp = GetProcAddress(d3dc, "D3DCompile")
        };
        if (f1.fn != nullptr && f2.fn != nullptr) {
            g_d3d_api.d3d11_dll = d3d11;
            g_d3d_api.d3dcompiler_dll = d3dc;
            g_d3d_api.D3D11CreateDevice = f1.fn;
            g_d3d_api.D3DCompile = f2.fn;
            g_d3d_api.ok = true;
            g_d3d_api.attempted = true;
            ReleaseSRWLockExclusive(&g_d3d_api_lock);
            return true;
        }
    }

    if (d3d11 != nullptr) FreeLibrary(d3d11);
    if (d3dc != nullptr) FreeLibrary(d3dc);
    g_d3d_api.attempted = true;
    g_d3d_api.ok = false;
    ReleaseSRWLockExclusive(&g_d3d_api_lock);
    return false;
}

static const char k_hlsl_quad[] =
    "cbuffer Params : register(b0) { float4 uv_rect; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VSOut vs_main(uint id : SV_VertexID) {\n"
    "    float2 q = float2((id & 1u) ? 1.0 : 0.0, (id & 2u) ? 1.0 : 0.0);\n"
    "    VSOut o;\n"
    "    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.0, 1.0);\n"
    "    o.uv = uv_rect.xy + q * uv_rect.zw;\n"
    "    return o;\n"
    "}\n"
    "Texture2D tex0 : register(t0);\n"
    "SamplerState samp0 : register(s0);\n"
    "float4 ps_bgra(VSOut i) : SV_Target {\n"
    "    float4 c = tex0.Sample(samp0, i.uv);\n"
    "    return float4(c.rgb, 1.0);\n"
    "}\n"
    "Texture2D<float> tex_y : register(t0);\n"
    "Texture2D<float2> tex_uv : register(t1);\n"
    "float4 nv12(VSOut i, float4 k) {\n"
    "    int2 p = int2(i.pos.xy);\n"
    "    float y = tex_y.Load(int3(p, 0));\n"
    "    float2 uv = tex_uv.Load(int3(p >> 1, 0));\n"
    "    float yv = max(0.0, (y - 16.0 / 255.0) * (255.0 / 219.0));\n"
    "    float u = uv.x - 128.0 / 255.0;\n"
    "    float v = uv.y - 128.0 / 255.0;\n"
    "    float r = saturate(yv + k.x * v);\n"
    "    float g = saturate(yv - k.y * u - k.z * v);\n"
    "    float b = saturate(yv + k.w * u);\n"
    "    return float4(r, g, b, 1.0);\n"
    "}\n"
    "float4 ps_nv12(VSOut i) : SV_Target { return nv12(i, float4(1.596027, 0.391762, 0.812968, 2.017232)); }\n"
    "float4 ps_nv12_709(VSOut i) : SV_Target { return nv12(i, float4(1.792741, 0.213249, 0.532909, 2.112402)); }\n";

static bool rs_compile_shader(const char *entry, const char *target, ID3DBlob **out_blob) {
    *out_blob = nullptr;
    ID3DBlob *err_blob = nullptr;
    HRESULT hr = g_d3d_api.D3DCompile(
        k_hlsl_quad, sizeof(k_hlsl_quad) - 1u, "rs_quad.hlsl",
        nullptr, nullptr, entry, target, 0u, 0u, out_blob, &err_blob);
    if (err_blob != nullptr) {
        err_blob->lpVtbl->Release(err_blob);
    }
    if (FAILED(hr) || *out_blob == nullptr) {
        if (*out_blob != nullptr) {
            (*out_blob)->lpVtbl->Release(*out_blob);
            *out_blob = nullptr;
        }
        return false;
    }
    return true;
}

static bool rs_d3d_create_dev(
    bool allow_warp,
    ID3D11Device **out_dev,
    ID3D11DeviceContext **out_ctx,
    D3D_DRIVER_TYPE *out_type) {
    static const D3D_FEATURE_LEVEL k_levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = g_d3d_api.D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        k_levels, (UINT)(sizeof(k_levels) / sizeof(k_levels[0])),
        D3D11_SDK_VERSION, out_dev, &got, out_ctx);
    if (SUCCEEDED(hr) && *out_dev != nullptr && *out_ctx != nullptr) {
        if (out_type != nullptr) *out_type = D3D_DRIVER_TYPE_HARDWARE;
        return true;
    }
    if (!allow_warp) return false;

    hr = g_d3d_api.D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        k_levels, (UINT)(sizeof(k_levels) / sizeof(k_levels[0])),
        D3D11_SDK_VERSION, out_dev, &got, out_ctx);
    if (SUCCEEDED(hr) && *out_dev != nullptr && *out_ctx != nullptr) {
        if (out_type != nullptr) *out_type = D3D_DRIVER_TYPE_WARP;
        return true;
    }
    return false;
}

/* The device is gone (display sleep, driver update or reset, GPU hang): make a new one. */
static bool rs_d3d_hr_lost(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
           hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

struct rs_win_d3d11 {
    proven_allocator_t       alloc;
    HWND                     hwnd;
    D3D_DRIVER_TYPE          driver_type;
    bool                     flip_model;
    bool                     lost;
    bool                     occluded;   /* the last Present was not shown (monitor off, locked, covered) */

    ID3D11Device            *dev;
    ID3D11DeviceContext     *ctx;
    IDXGISwapChain          *swap;
    ID3D11RenderTargetView  *rtv;
    ID3D11VertexShader      *vs;
    ID3D11PixelShader       *ps;
    ID3D11Buffer            *cb;
    ID3D11SamplerState      *samp_linear;
    ID3D11SamplerState      *samp_point;

    ID3D11Texture2D         *tex;
    ID3D11ShaderResourceView *srv;
    uint32_t                 tex_w;
    uint32_t                 tex_h;
    int                      rt_w;
    int                      rt_h;
    D3D11_MAPPED_SUBRESOURCE map;        /* pData set while tex is mapped */
    bool                     filled;     /* tex and uv hold a picture to present */
    rs_uv_rect_t             uv;
};

static bool rs_d3d_create_rtv(rs_win_d3d11_t *d, int w, int h) {
    if (d->rtv != nullptr) {
        ID3D11RenderTargetView_Release(d->rtv);
        d->rtv = nullptr;
    }
    ID3D11Texture2D *bb = nullptr;
    HRESULT hr = IDXGISwapChain_GetBuffer(d->swap, 0u, &rs_iid_ID3D11Texture2D, (void **)&bb);
    if (FAILED(hr) || bb == nullptr) return false;
    hr = ID3D11Device_CreateRenderTargetView(d->dev, (ID3D11Resource *)bb, nullptr, &d->rtv);
    ID3D11Texture2D_Release(bb);
    if (FAILED(hr) || d->rtv == nullptr) return false;
    d->rt_w = w;
    d->rt_h = h;
    return true;
}

static bool rs_d3d_resize_swap(rs_win_d3d11_t *d, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (d->rtv != nullptr && d->rt_w == w && d->rt_h == h) return true;

    ID3D11DeviceContext_OMSetRenderTargets(d->ctx, 0u, nullptr, nullptr);
    if (d->rtv != nullptr) {
        ID3D11RenderTargetView_Release(d->rtv);
        d->rtv = nullptr;
    }
    HRESULT hr = IDXGISwapChain_ResizeBuffers(
        d->swap, 0u, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0u);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) {
            d->lost = true;
        }
        return false;
    }
    return rs_d3d_create_rtv(d, w, h);
}

static bool rs_d3d_ensure_tex(rs_win_d3d11_t *d, uint32_t w, uint32_t h) {
    if (d->tex != nullptr && d->srv != nullptr && d->tex_w == w && d->tex_h == h) {
        return true;
    }
    if (d->srv != nullptr) {
        ID3D11ShaderResourceView_Release(d->srv);
        d->srv = nullptr;
    }
    if (d->tex != nullptr) {
        ID3D11Texture2D_Release(d->tex);
        d->tex = nullptr;
    }
    d->tex_w = 0u;
    d->tex_h = 0u;

    D3D11_TEXTURE2D_DESC td = {
        .Width = w,
        .Height = h,
        .MipLevels = 1u,
        .ArraySize = 1u,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
        .SampleDesc = { .Count = 1u, .Quality = 0u },
        .Usage = D3D11_USAGE_DYNAMIC,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };
    HRESULT hr = ID3D11Device_CreateTexture2D(d->dev, &td, nullptr, &d->tex);
    if (FAILED(hr) || d->tex == nullptr) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
        .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
        .Texture2D = { .MostDetailedMip = 0u, .MipLevels = 1u },
    };
    hr = ID3D11Device_CreateShaderResourceView(d->dev, (ID3D11Resource *)d->tex, &srvd, &d->srv);
    if (FAILED(hr) || d->srv == nullptr) {
        ID3D11Texture2D_Release(d->tex);
        d->tex = nullptr;
        return false;
    }
    d->tex_w = w;
    d->tex_h = h;
    return true;
}

rs_win_d3d11_t *rs_win_d3d11_create(
    HWND target_hwnd,
    proven_allocator_t alloc,
    char *out_desc,
    size_t desc_cap) {
    if (target_hwnd == nullptr || !proven_alloc_is_valid(alloc) || !rs_ensure_d3d_api()) {
        return nullptr;
    }

    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_d3d11_t), 16u);
    if (!proven_is_ok(mem.err)) return nullptr;
    rs_win_d3d11_t *d = (rs_win_d3d11_t *)mem.value.ptr;
    memset(d, 0, sizeof(*d));
    d->alloc = alloc;
    d->hwnd = target_hwnd;

    if (!rs_d3d_create_dev(true, &d->dev, &d->ctx, &d->driver_type)) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    ID3DBlob *vsb = nullptr;
    ID3DBlob *psb = nullptr;
    if (!rs_compile_shader("vs_main", "vs_4_0", &vsb) ||
        !rs_compile_shader("ps_bgra", "ps_4_0", &psb)) {
        if (vsb != nullptr) vsb->lpVtbl->Release(vsb);
        if (psb != nullptr) psb->lpVtbl->Release(psb);
        rs_win_d3d11_destroy(d);
        return nullptr;
    }
    HRESULT hr = ID3D11Device_CreateVertexShader(
        d->dev, vsb->lpVtbl->GetBufferPointer(vsb), vsb->lpVtbl->GetBufferSize(vsb),
        nullptr, &d->vs);
    vsb->lpVtbl->Release(vsb);
    if (SUCCEEDED(hr)) {
        hr = ID3D11Device_CreatePixelShader(
            d->dev, psb->lpVtbl->GetBufferPointer(psb), psb->lpVtbl->GetBufferSize(psb),
            nullptr, &d->ps);
    }
    psb->lpVtbl->Release(psb);
    if (FAILED(hr) || d->vs == nullptr || d->ps == nullptr) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    D3D11_BUFFER_DESC cbd = {
        .ByteWidth = 16u,
        .Usage = D3D11_USAGE_DYNAMIC,
        .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };
    if (FAILED(ID3D11Device_CreateBuffer(d->dev, &cbd, nullptr, &d->cb)) || d->cb == nullptr) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    D3D11_SAMPLER_DESC sd = {
        .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
        .MaxLOD = D3D11_FLOAT32_MAX,
    };
    if (FAILED(ID3D11Device_CreateSamplerState(d->dev, &sd, &d->samp_linear)) || d->samp_linear == nullptr) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (FAILED(ID3D11Device_CreateSamplerState(d->dev, &sd, &d->samp_point)) || d->samp_point == nullptr) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    IDXGIDevice *dxgi_dev = nullptr;
    IDXGIAdapter *adapter = nullptr;
    IDXGIFactory *factory = nullptr;
    if (FAILED(ID3D11Device_QueryInterface(d->dev, &rs_iid_IDXGIDevice, (void **)&dxgi_dev)) ||
        dxgi_dev == nullptr ||
        FAILED(IDXGIDevice_GetParent(dxgi_dev, &rs_iid_IDXGIAdapter, (void **)&adapter)) ||
        adapter == nullptr ||
        FAILED(IDXGIAdapter_GetParent(adapter, &rs_iid_IDXGIFactory, (void **)&factory)) ||
        factory == nullptr) {
        if (factory != nullptr) IDXGIFactory_Release(factory);
        if (adapter != nullptr) IDXGIAdapter_Release(adapter);
        if (dxgi_dev != nullptr) IDXGIDevice_Release(dxgi_dev);
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    (void)IDXGIFactory_MakeWindowAssociation(
        factory, target_hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);

    RECT cr = { 0 };
    if (!GetClientRect(target_hwnd, &cr)) {
        cr.right = 1;
        cr.bottom = 1;
    }
    int w = cr.right - cr.left;
    int h = cr.bottom - cr.top;
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    IDXGIFactory2 *factory2 = nullptr;
    if (SUCCEEDED(IDXGIFactory_QueryInterface(factory, &rs_iid_IDXGIFactory2, (void **)&factory2)) &&
        factory2 != nullptr) {
        DXGI_SWAP_CHAIN_DESC1 scd1 = {
            .Width = (UINT)w,
            .Height = (UINT)h,
            .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
            .SampleDesc = { .Count = 1u, .Quality = 0u },
            .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
            .BufferCount = 2u,
            .Scaling = DXGI_SCALING_STRETCH,
            .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD,
        };
        IDXGISwapChain1 *sc1 = nullptr;
        if (SUCCEEDED(IDXGIFactory2_CreateSwapChainForHwnd(
                factory2, (IUnknown *)d->dev, target_hwnd, &scd1, nullptr, nullptr, &sc1)) &&
            sc1 != nullptr) {
            d->swap = (IDXGISwapChain *)sc1;
            d->flip_model = true;
        }
        IDXGIFactory2_Release(factory2);
    }

    if (d->swap == nullptr) {
        DXGI_SWAP_CHAIN_DESC scd = {
            .BufferDesc = {
                .Width = (UINT)w,
                .Height = (UINT)h,
                .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
            },
            .SampleDesc = { .Count = 1u, .Quality = 0u },
            .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
            .BufferCount = 1u,
            .OutputWindow = target_hwnd,
            .Windowed = TRUE,
            .SwapEffect = DXGI_SWAP_EFFECT_DISCARD,
        };
        (void)IDXGIFactory_CreateSwapChain(factory, (IUnknown *)d->dev, &scd, &d->swap);
        d->flip_model = false;
    }

    IDXGIFactory_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_dev);

    if (d->swap == nullptr || !rs_d3d_create_rtv(d, w, h)) {
        rs_win_d3d11_destroy(d);
        return nullptr;
    }

    if (out_desc != nullptr && desc_cap > 0u) {
        snprintf(out_desc, desc_cap, "%s", rs_win_d3d11_backend_name(d));
    }
    return d;
}

void rs_win_d3d11_destroy(rs_win_d3d11_t *d) {
    if (d == nullptr) return;
    rs_win_d3d11_unmap(d);
    if (d->ctx != nullptr) {
        ID3D11DeviceContext_ClearState(d->ctx);
        ID3D11DeviceContext_Flush(d->ctx);
    }
    if (d->srv != nullptr) ID3D11ShaderResourceView_Release(d->srv);
    if (d->tex != nullptr) ID3D11Texture2D_Release(d->tex);
    if (d->samp_linear != nullptr) ID3D11SamplerState_Release(d->samp_linear);
    if (d->samp_point != nullptr) ID3D11SamplerState_Release(d->samp_point);
    if (d->cb != nullptr) ID3D11Buffer_Release(d->cb);
    if (d->vs != nullptr) ID3D11VertexShader_Release(d->vs);
    if (d->ps != nullptr) ID3D11PixelShader_Release(d->ps);
    if (d->rtv != nullptr) ID3D11RenderTargetView_Release(d->rtv);
    if (d->swap != nullptr) IDXGISwapChain_Release(d->swap);
    if (d->ctx != nullptr) ID3D11DeviceContext_Release(d->ctx);
    if (d->dev != nullptr) ID3D11Device_Release(d->dev);
    proven_allocator_t alloc = d->alloc;
    alloc.free_fn(alloc.ctx, d);
}

bool rs_win_d3d11_lost(const rs_win_d3d11_t *d) {
    return d != nullptr && d->lost;
}

bool rs_win_d3d11_occluded(const rs_win_d3d11_t *d) {
    return d != nullptr && d->occluded;
}

bool rs_win_d3d11_shown_again(rs_win_d3d11_t *d) {
    if (d == nullptr || d->lost || d->swap == nullptr) return true;
    HRESULT hr = IDXGISwapChain_Present(d->swap, 0u, DXGI_PRESENT_TEST);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) d->lost = true;
        return true;                    /* the next paint finds out and recreates */
    }
    return hr != DXGI_STATUS_OCCLUDED;
}

const char *rs_win_d3d11_backend_name(const rs_win_d3d11_t *d) {
    if (d == nullptr) return "GDI";
    return (d->driver_type == D3D_DRIVER_TYPE_WARP) ? "D3D11 (WARP)" : "D3D11 (Hardware)";
}

void rs_win_d3d11_unmap(rs_win_d3d11_t *d) {
    if (d == nullptr || d->map.pData == nullptr) return;
    ID3D11DeviceContext_Unmap(d->ctx, (ID3D11Resource *)d->tex, 0u);
    d->map = (D3D11_MAPPED_SUBRESOURCE){ 0 };
}

bool rs_win_d3d11_mapped(const rs_win_d3d11_t *d, uint32_t surf_w, uint32_t surf_h) {
    return d != nullptr && d->map.pData != nullptr && d->tex_w == surf_w && d->tex_h == surf_h;
}

bool rs_win_d3d11_map(rs_win_d3d11_t *d, uint32_t surf_w, uint32_t surf_h) {
    if (d == nullptr || d->lost || surf_w == 0u || surf_h == 0u ||
        surf_w > (uint32_t)(INT32_MAX / 4) || surf_h > (uint32_t)INT32_MAX) {
        return false;
    }
    rs_win_d3d11_unmap(d);
    d->filled = false;
    if (!rs_d3d_ensure_tex(d, surf_w, surf_h)) return false;
    D3D11_MAPPED_SUBRESOURCE m = { 0 };
    HRESULT hr = ID3D11DeviceContext_Map(
        d->ctx, (ID3D11Resource *)d->tex, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &m);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) d->lost = true;
        return false;
    }
    d->map = m;
    if (m.pData == nullptr || (size_t)m.RowPitch < (size_t)surf_w * 4u) {
        ID3D11DeviceContext_Unmap(d->ctx, (ID3D11Resource *)d->tex, 0u);
        d->map = (D3D11_MAPPED_SUBRESOURCE){ 0 };
        return false;
    }
    return true;
}

bool rs_win_d3d11_fill_bgra(
    rs_win_d3d11_t *d,
    const uint8_t *pixels,
    size_t pixels_size,
    uint32_t surf_w,
    uint32_t surf_h,
    RECT src_rect) {
    if (pixels == nullptr || !rs_win_d3d11_mapped(d, surf_w, surf_h)) return false;
    size_t row_bytes = 0u;
    size_t total_need = 0u;
    if (PROVEN_CKD_MUL(&row_bytes, (size_t)surf_w, 4u) ||
        PROVEN_CKD_MUL(&total_need, row_bytes, (size_t)surf_h) ||
        pixels_size < total_need) {
        return false;
    }
    rs_rect_i32_t rs_src = {
        .left = src_rect.left,
        .top = src_rect.top,
        .right = src_rect.right,
        .bottom = src_rect.bottom,
    };
    if (!rs_compute_uv_rect(surf_w, surf_h, rs_src, &d->uv)) return false;
    uint8_t *dst_rows = (uint8_t *)d->map.pData;
    for (uint32_t y = 0u; y < surf_h; ++y) {
        memcpy(dst_rows + (size_t)y * (size_t)d->map.RowPitch,
               pixels + (size_t)y * row_bytes,
               row_bytes);
    }
    d->filled = true;
    return true;
}

bool rs_win_d3d11_present(
    rs_win_d3d11_t *d,
    RECT dst_rect,
    int canvas_w,
    int canvas_h,
    bool crisp_nearest) {
    rs_win_d3d11_unmap(d);
    if (d == nullptr || d->lost || !d->filled || canvas_w <= 0 || canvas_h <= 0) return false;
    if (!rs_d3d_resize_swap(d, canvas_w, canvas_h)) return false;
    rs_uv_rect_t uv = d->uv;

    D3D11_MAPPED_SUBRESOURCE cbm = { 0 };
    HRESULT hr = ID3D11DeviceContext_Map(
        d->ctx, (ID3D11Resource *)d->cb, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &cbm);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) d->lost = true;
        return false;
    }
    if (cbm.pData == nullptr) {
        ID3D11DeviceContext_Unmap(d->ctx, (ID3D11Resource *)d->cb, 0u);
        return false;
    }
    float uv4[4] = { uv.u0, uv.v0, uv.u_span, uv.v_span };
    memcpy(cbm.pData, uv4, sizeof(uv4));
    ID3D11DeviceContext_Unmap(d->ctx, (ID3D11Resource *)d->cb, 0u);

    float clear_rgba[4] = { 20.0f / 255.0f, 22.0f / 255.0f, 26.0f / 255.0f, 1.0f };
    ID3D11DeviceContext_OMSetRenderTargets(d->ctx, 1u, &d->rtv, nullptr);
    ID3D11DeviceContext_ClearRenderTargetView(d->ctx, d->rtv, clear_rgba);

    int64_t dw = (int64_t)dst_rect.right - (int64_t)dst_rect.left;
    int64_t dh = (int64_t)dst_rect.bottom - (int64_t)dst_rect.top;
    if (dw > 0 && dh > 0) {
        D3D11_VIEWPORT vp = {
            .TopLeftX = (float)dst_rect.left,
            .TopLeftY = (float)dst_rect.top,
            .Width = (float)dw,
            .Height = (float)dh,
            .MinDepth = 0.0f,
            .MaxDepth = 1.0f,
        };
        ID3D11DeviceContext_RSSetViewports(d->ctx, 1u, &vp);
        ID3D11DeviceContext_IASetPrimitiveTopology(
            d->ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_IASetInputLayout(d->ctx, nullptr);
        ID3D11DeviceContext_VSSetShader(d->ctx, d->vs, nullptr, 0u);
        ID3D11DeviceContext_VSSetConstantBuffers(d->ctx, 0u, 1u, &d->cb);
        ID3D11DeviceContext_PSSetShader(d->ctx, d->ps, nullptr, 0u);
        ID3D11DeviceContext_PSSetShaderResources(d->ctx, 0u, 1u, &d->srv);
        ID3D11SamplerState *samp = crisp_nearest ? d->samp_point : d->samp_linear;
        ID3D11DeviceContext_PSSetSamplers(d->ctx, 0u, 1u, &samp);
        ID3D11DeviceContext_Draw(d->ctx, 4u, 0u);
    }

    ID3D11ShaderResourceView *null_srv = nullptr;
    ID3D11DeviceContext_PSSetShaderResources(d->ctx, 0u, 1u, &null_srv);

    hr = IDXGISwapChain_Present(d->swap, 1u, 0u);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) d->lost = true;
        return false;
    }
    d->occluded = (hr == DXGI_STATUS_OCCLUDED);
    return true;
}

struct rs_win_d3d11_nv12_conv {
    proven_allocator_t        alloc;
    bool                      lost;
    ID3D11Device             *dev;
    ID3D11DeviceContext      *ctx;
    ID3D11VertexShader       *vs;
    ID3D11PixelShader        *ps[2];   /* BT.601, BT.709 */
    ID3D11Buffer             *cb;
    ID3D11Texture2D          *y_tex;
    ID3D11ShaderResourceView *y_srv;
    ID3D11Texture2D          *uv_tex;
    ID3D11ShaderResourceView *uv_srv;
    ID3D11Texture2D          *rt_tex;
    ID3D11RenderTargetView   *rtv;
    ID3D11Texture2D          *stg_tex;
    uint32_t                  w;
    uint32_t                  h;
};

static void rs_nv12_release_targets(rs_win_d3d11_nv12_conv_t *c) {
    if (c->y_srv != nullptr) { ID3D11ShaderResourceView_Release(c->y_srv); c->y_srv = nullptr; }
    if (c->y_tex != nullptr) { ID3D11Texture2D_Release(c->y_tex); c->y_tex = nullptr; }
    if (c->uv_srv != nullptr) { ID3D11ShaderResourceView_Release(c->uv_srv); c->uv_srv = nullptr; }
    if (c->uv_tex != nullptr) { ID3D11Texture2D_Release(c->uv_tex); c->uv_tex = nullptr; }
    if (c->rtv != nullptr) { ID3D11RenderTargetView_Release(c->rtv); c->rtv = nullptr; }
    if (c->rt_tex != nullptr) { ID3D11Texture2D_Release(c->rt_tex); c->rt_tex = nullptr; }
    if (c->stg_tex != nullptr) { ID3D11Texture2D_Release(c->stg_tex); c->stg_tex = nullptr; }
    c->w = 0u;
    c->h = 0u;
}

static bool rs_nv12_ensure_targets(rs_win_d3d11_nv12_conv_t *c, uint32_t w, uint32_t h) {
    if (c->w == w && c->h == h && c->rtv != nullptr && c->stg_tex != nullptr) return true;
    rs_nv12_release_targets(c);

    uint32_t uvw = (w + 1u) / 2u;
    uint32_t uvh = (h + 1u) / 2u;

    D3D11_TEXTURE2D_DESC yd = {
        .Width = w, .Height = h, .MipLevels = 1u, .ArraySize = 1u,
        .Format = DXGI_FORMAT_R8_UNORM, .SampleDesc = { 1u, 0u },
        .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };
    D3D11_TEXTURE2D_DESC uvd = {
        .Width = uvw, .Height = uvh, .MipLevels = 1u, .ArraySize = 1u,
        .Format = DXGI_FORMAT_R8G8_UNORM, .SampleDesc = { 1u, 0u },
        .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };
    D3D11_TEXTURE2D_DESC rtd = {
        .Width = w, .Height = h, .MipLevels = 1u, .ArraySize = 1u,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = { 1u, 0u },
        .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET,
    };
    D3D11_TEXTURE2D_DESC std = {
        .Width = w, .Height = h, .MipLevels = 1u, .ArraySize = 1u,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = { 1u, 0u },
        .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ,
    };

    if (FAILED(ID3D11Device_CreateTexture2D(c->dev, &yd, nullptr, &c->y_tex)) ||
        FAILED(ID3D11Device_CreateTexture2D(c->dev, &uvd, nullptr, &c->uv_tex)) ||
        FAILED(ID3D11Device_CreateTexture2D(c->dev, &rtd, nullptr, &c->rt_tex)) ||
        FAILED(ID3D11Device_CreateTexture2D(c->dev, &std, nullptr, &c->stg_tex))) {
        rs_nv12_release_targets(c);
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC ysd = {
        .Format = DXGI_FORMAT_R8_UNORM, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
        .Texture2D = { .MipLevels = 1u },
    };
    D3D11_SHADER_RESOURCE_VIEW_DESC uvsd = {
        .Format = DXGI_FORMAT_R8G8_UNORM, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
        .Texture2D = { .MipLevels = 1u },
    };
    if (FAILED(ID3D11Device_CreateShaderResourceView(c->dev, (ID3D11Resource *)c->y_tex, &ysd, &c->y_srv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(c->dev, (ID3D11Resource *)c->uv_tex, &uvsd, &c->uv_srv)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(c->dev, (ID3D11Resource *)c->rt_tex, nullptr, &c->rtv))) {
        rs_nv12_release_targets(c);
        return false;
    }
    c->w = w;
    c->h = h;
    return true;
}

rs_win_d3d11_nv12_conv_t *rs_win_d3d11_nv12_create(proven_allocator_t alloc) {
    if (!proven_alloc_is_valid(alloc) || !rs_ensure_d3d_api()) return nullptr;

    proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, sizeof(rs_win_d3d11_nv12_conv_t), 16u);
    if (!proven_is_ok(mem.err)) return nullptr;
    rs_win_d3d11_nv12_conv_t *c = (rs_win_d3d11_nv12_conv_t *)mem.value.ptr;
    memset(c, 0, sizeof(*c));
    c->alloc = alloc;

    /* Offscreen readback only benefits when a hardware GPU is available. */
    D3D_DRIVER_TYPE dt = D3D_DRIVER_TYPE_HARDWARE;
    if (!rs_d3d_create_dev(false, &c->dev, &c->ctx, &dt)) {
        rs_win_d3d11_nv12_destroy(c);
        return nullptr;
    }

    ID3DBlob *vsb = nullptr;
    if (!rs_compile_shader("vs_main", "vs_4_0", &vsb)) {
        rs_win_d3d11_nv12_destroy(c);
        return nullptr;
    }
    HRESULT hr = ID3D11Device_CreateVertexShader(
        c->dev, vsb->lpVtbl->GetBufferPointer(vsb), vsb->lpVtbl->GetBufferSize(vsb), nullptr, &c->vs);
    vsb->lpVtbl->Release(vsb);
    for (int i = 0; i < 2 && SUCCEEDED(hr); ++i) {
        ID3DBlob *psb = nullptr;
        if (!rs_compile_shader(i == 0 ? "ps_nv12" : "ps_nv12_709", "ps_4_0", &psb)) {
            hr = E_FAIL;
            break;
        }
        hr = ID3D11Device_CreatePixelShader(
            c->dev, psb->lpVtbl->GetBufferPointer(psb), psb->lpVtbl->GetBufferSize(psb), nullptr, &c->ps[i]);
        psb->lpVtbl->Release(psb);
    }
    if (FAILED(hr) || c->vs == nullptr || c->ps[0] == nullptr || c->ps[1] == nullptr) {
        rs_win_d3d11_nv12_destroy(c);
        return nullptr;
    }

    static const float k_full_uv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    D3D11_BUFFER_DESC cbd = {
        .ByteWidth = 16u,
        .Usage = D3D11_USAGE_IMMUTABLE,
        .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
    };
    D3D11_SUBRESOURCE_DATA init = { .pSysMem = k_full_uv };
    if (FAILED(ID3D11Device_CreateBuffer(c->dev, &cbd, &init, &c->cb)) || c->cb == nullptr) {
        rs_win_d3d11_nv12_destroy(c);
        return nullptr;
    }
    return c;
}

void rs_win_d3d11_nv12_destroy(rs_win_d3d11_nv12_conv_t *c) {
    if (c == nullptr) return;
    if (c->ctx != nullptr) {
        ID3D11DeviceContext_ClearState(c->ctx);
        ID3D11DeviceContext_Flush(c->ctx);
    }
    rs_nv12_release_targets(c);
    if (c->cb != nullptr) ID3D11Buffer_Release(c->cb);
    if (c->vs != nullptr) ID3D11VertexShader_Release(c->vs);
    for (int i = 0; i < 2; ++i) {
        if (c->ps[i] != nullptr) ID3D11PixelShader_Release(c->ps[i]);
    }
    if (c->ctx != nullptr) ID3D11DeviceContext_Release(c->ctx);
    if (c->dev != nullptr) ID3D11Device_Release(c->dev);
    proven_allocator_t alloc = c->alloc;
    alloc.free_fn(alloc.ctx, c);
}

bool rs_win_d3d11_nv12_to_bgra(
    rs_win_d3d11_nv12_conv_t *c,
    const uint8_t *nv12,
    size_t nv12_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint32_t plane_height,
    uint8_t *out_bgra) {
    if (c == nullptr || c->lost || nv12 == nullptr || out_bgra == nullptr ||
        width == 0u || height == 0u || width > 8192u || height > 8192u) {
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

    if (!rs_nv12_ensure_targets(c, width, height)) return false;

    const uint8_t *y_plane = nv12;
    const uint8_t *uv_plane = nv12 + y_plane_bytes;
    D3D11_MAPPED_SUBRESOURCE ym = { 0 };
    HRESULT hr = ID3D11DeviceContext_Map(
        c->ctx, (ID3D11Resource *)c->y_tex, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &ym);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) c->lost = true;
        return false;
    }
    if (ym.pData == nullptr || (size_t)ym.RowPitch < (size_t)width) {
        ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->y_tex, 0u);
        return false;
    }
    for (uint32_t y = 0u; y < height; ++y) {
        memcpy((uint8_t *)ym.pData + (size_t)y * (size_t)ym.RowPitch,
               y_plane + (size_t)y * (size_t)stride, width);
    }
    ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->y_tex, 0u);

    uint32_t uvw = (width + 1u) / 2u;
    uint32_t uvh = (height + 1u) / 2u;
    size_t uv_row_bytes = (size_t)uvw * 2u;
    D3D11_MAPPED_SUBRESOURCE uvm = { 0 };
    hr = ID3D11DeviceContext_Map(
        c->ctx, (ID3D11Resource *)c->uv_tex, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &uvm);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) c->lost = true;
        return false;
    }
    if (uvm.pData == nullptr || (size_t)uvm.RowPitch < uv_row_bytes) {
        ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->uv_tex, 0u);
        return false;
    }
    size_t uv_copy = uv_row_bytes;
    if (uv_copy > (size_t)stride) uv_copy = (size_t)stride;
    for (uint32_t y = 0u; y < uvh; ++y) {
        uint8_t *dst_row = (uint8_t *)uvm.pData + (size_t)y * (size_t)uvm.RowPitch;
        if (uv_copy < uv_row_bytes) memset(dst_row, 128, uv_row_bytes);
        memcpy(dst_row, uv_plane + (size_t)y * (size_t)stride, uv_copy);
    }
    ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->uv_tex, 0u);

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    ID3D11DeviceContext_OMSetRenderTargets(c->ctx, 1u, &c->rtv, nullptr);
    ID3D11DeviceContext_RSSetViewports(c->ctx, 1u, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(c->ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(c->ctx, nullptr);
    ID3D11DeviceContext_VSSetShader(c->ctx, c->vs, nullptr, 0u);
    ID3D11DeviceContext_VSSetConstantBuffers(c->ctx, 0u, 1u, &c->cb);
    ID3D11DeviceContext_PSSetShader(c->ctx, c->ps[rs_video_is_bt709(height) ? 1 : 0], nullptr, 0u);
    ID3D11ShaderResourceView *srvs[2] = { c->y_srv, c->uv_srv };
    ID3D11DeviceContext_PSSetShaderResources(c->ctx, 0u, 2u, srvs);
    ID3D11DeviceContext_Draw(c->ctx, 4u, 0u);
    ID3D11ShaderResourceView *null_srvs[2] = { nullptr, nullptr };
    ID3D11DeviceContext_PSSetShaderResources(c->ctx, 0u, 2u, null_srvs);
    ID3D11DeviceContext_OMSetRenderTargets(c->ctx, 0u, nullptr, nullptr);

    ID3D11DeviceContext_CopyResource(
        c->ctx, (ID3D11Resource *)c->stg_tex, (ID3D11Resource *)c->rt_tex);

    D3D11_MAPPED_SUBRESOURCE sm = { 0 };
    hr = ID3D11DeviceContext_Map(
        c->ctx, (ID3D11Resource *)c->stg_tex, 0u, D3D11_MAP_READ, 0u, &sm);
    if (FAILED(hr)) {
        if (rs_d3d_hr_lost(hr)) c->lost = true;
        return false;
    }
    size_t bgra_row = (size_t)width * 4u;
    if (sm.pData == nullptr || (size_t)sm.RowPitch < bgra_row) {
        ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->stg_tex, 0u);
        return false;
    }
    for (uint32_t y = 0u; y < height; ++y) {
        memcpy(out_bgra + (size_t)y * bgra_row,
               (const uint8_t *)sm.pData + (size_t)y * (size_t)sm.RowPitch,
               bgra_row);
    }
    ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->stg_tex, 0u);
    return true;
}

bool rs_win_d3d11_nv12_lost(const rs_win_d3d11_nv12_conv_t *c) {
    return c != nullptr && c->lost;
}

#endif /* _WIN32 */
